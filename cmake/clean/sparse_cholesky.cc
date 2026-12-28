// Copyright (c), ETH Zurich and UNC Chapel Hill.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//     * Redistributions of source code must retain the above copyright
//       notice, this list of conditions and the following disclaimer.
//
//     * Redistributions in binary form must reproduce the above copyright
//       notice, this list of conditions and the following disclaimer in the
//       documentation and/or other materials provided with the distribution.
//
//     * Neither the name of ETH Zurich and UNC Chapel Hill nor the names of
//       its contributors may be used to endorse or promote products derived
//       from this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.

#include "colmap/optim/sparse_cholesky.h"

#include "colmap/util/logging.h"

#include <algorithm>
#include <cstddef>
#include <numeric>

#include <Eigen/Cholesky>
#include <Eigen/Dense>

namespace colmap {
namespace {

// Up to this size a part is always solved densely: it fits in the cache.
constexpr int kMaxAlwaysDenseSize = 64;

// Above this size a part is never solved densely (2 GB for one part).
constexpr int kMaxDenseSize = 16000;

// How many times faster one multiply-add runs in the dense blocked code than in
// the simplicial one. Kept on the low side of what is usually measured, so that
// dense is only taken where it clearly wins.
constexpr double kDenseSpeedup = 4.0;

// Parts are worked on at the same time only from this size on.
constexpr int kMinParallelSize = 400;
constexpr int kMaxNumThreads = 4;

// Eigen's simplicial LLT plus the work its factorization will take, which is
// known once the pattern has been analyzed.
class SimplicialLLTWithCost
    : public Eigen::SimplicialLLT<Eigen::SparseMatrix<double>> {
 public:
  double NumMultiplyAdds() const {
    return 0.5 * this->m_nonZerosPerCol.cast<double>().squaredNorm();
  }
};

int FindRoot(std::vector<int>* parent, int i) {
  while ((*parent)[i] != i) {
    (*parent)[i] = (*parent)[(*parent)[i]];
    i = (*parent)[i];
  }
  return i;
}

}  // namespace

struct SparseCholeskyWithFallbackSolver::Block {
  // Rows of the full matrix that belong to this part, ascending.
  std::vector<int> rows;

  // Lower triangle of this part, and the next value to be filled in.
  Eigen::SparseMatrix<double> lower;
  Eigen::Index cursor = 0;

  // Only one of the two is there: `dense` when use_dense is set.
  bool use_dense = false;
  std::unique_ptr<SimplicialLLTWithCost> simplicial;
  Eigen::MatrixXd dense;

  bool Factorize() {
    if (!use_dense) {
      simplicial->factorize(lower);
      return simplicial->info() == Eigen::Success;
    }

    dense.setZero();
    for (Eigen::Index col = 0; col < lower.outerSize(); ++col) {
      for (Eigen::SparseMatrix<double>::InnerIterator it(lower, col); it;
           ++it) {
        dense(it.row(), it.col()) = it.value();
      }
    }
    // In place: afterwards the lower triangle of `dense` holds the factor.
    const Eigen::LLT<Eigen::Ref<Eigen::MatrixXd>> llt(dense);
    return llt.info() == Eigen::Success && dense.diagonal().allFinite();
  }

  void Solve(const Eigen::VectorXd& b, Eigen::VectorXd* x) const {
    const Eigen::Index size = static_cast<Eigen::Index>(rows.size());
    Eigen::VectorXd y(size);
    for (Eigen::Index i = 0; i < size; ++i) {
      y(i) = b(rows[i]);
    }
    if (use_dense) {
      dense.triangularView<Eigen::Lower>().solveInPlace(y);
      dense.transpose().triangularView<Eigen::Upper>().solveInPlace(y);
    } else {
      const Eigen::VectorXd z = simplicial->solve(y);
      y = z;
    }
    for (Eigen::Index i = 0; i < size; ++i) {
      (*x)(rows[i]) = y(i);
    }
  }
};

SparseCholeskyWithFallbackSolver::SparseCholeskyWithFallbackSolver() = default;
SparseCholeskyWithFallbackSolver::~SparseCholeskyWithFallbackSolver() = default;

void SparseCholeskyWithFallbackSolver::AnalyzePattern(
    const Eigen::SparseMatrix<double>& A) {
  THROW_CHECK_EQ(A.rows(), A.cols());
  const int size = static_cast<int>(A.cols());

  blocks_.clear();
  num_threads_ = 1;
  // The LDLT pattern is analyzed on first fallback, since the common case never
  // needs it.
  use_ldlt_ = false;

  // Find the parts that do not touch each other. Only the lower triangle is
  // read, here and below.
  std::vector<int> parent(size);
  std::iota(parent.begin(), parent.end(), 0);
  for (int col = 0; col < size; ++col) {
    for (Eigen::SparseMatrix<double>::InnerIterator it(A, col); it; ++it) {
      if (it.row() > col) {
        const int root1 = FindRoot(&parent, static_cast<int>(it.row()));
        const int root2 = FindRoot(&parent, col);
        parent[std::max(root1, root2)] = std::min(root1, root2);
      }
    }
  }

  block_of_.assign(size, -1);
  local_of_.assign(size, -1);
  for (int i = 0; i < size; ++i) {
    // The root is the smallest row of its part, so it has been seen already.
    const int root = FindRoot(&parent, i);
    if (root == i) {
      block_of_[i] = static_cast<int>(blocks_.size());
      blocks_.push_back(std::make_unique<Block>());
    } else {
      block_of_[i] = block_of_[root];
    }
    std::vector<int>& rows = blocks_[block_of_[i]]->rows;
    local_of_[i] = static_cast<int>(rows.size());
    rows.push_back(i);
  }

  // Build the lower triangle of each part. Rows keep their order inside a part,
  // so the columns come out sorted.
  for (const std::unique_ptr<Block>& block : blocks_) {
    const Eigen::Index block_size =
        static_cast<Eigen::Index>(block->rows.size());
    block->lower.resize(block_size, block_size);
  }
  std::vector<Eigen::Index> num_non_zeros(blocks_.size(), 0);
  for (int col = 0; col < size; ++col) {
    for (Eigen::SparseMatrix<double>::InnerIterator it(A, col); it; ++it) {
      if (it.row() >= col) {
        num_non_zeros[block_of_[col]] += 1;
      }
    }
  }
  for (size_t i = 0; i < blocks_.size(); ++i) {
    blocks_[i]->lower.reserve(num_non_zeros[i]);
  }
  for (int col = 0; col < size; ++col) {
    Eigen::SparseMatrix<double>& lower = blocks_[block_of_[col]]->lower;
    lower.startVec(local_of_[col]);
    for (Eigen::SparseMatrix<double>::InnerIterator it(A, col); it; ++it) {
      if (it.row() >= col) {
        lower.insertBackByOuterInner(local_of_[col], local_of_[it.row()]) =
            it.value();
      }
    }
  }

  // Choose how to solve each part.
  int num_large_blocks = 0;
  for (const std::unique_ptr<Block>& block : blocks_) {
    block->lower.finalize();
    const Eigen::Index block_size = block->lower.cols();
    if (block_size <= kMaxAlwaysDenseSize) {
      block->use_dense = true;
    } else {
      block->simplicial = std::make_unique<SimplicialLLTWithCost>();
      block->simplicial->analyzePattern(block->lower);
      const double n = static_cast<double>(block_size);
      block->use_dense =
          block_size <= kMaxDenseSize &&
          n * n * n / 6.0 <
              kDenseSpeedup * block->simplicial->NumMultiplyAdds();
    }
    if (block->use_dense) {
      block->simplicial.reset();
      block->dense.resize(block_size, block_size);
    }
    if (block_size >= kMinParallelSize) {
      num_large_blocks += 1;
    }
  }
  num_threads_ = std::max(1, std::min(num_large_blocks, kMaxNumThreads));
}

bool SparseCholeskyWithFallbackSolver::FactorizeBlocks(
    const Eigen::SparseMatrix<double>& A) {
  THROW_CHECK_EQ(static_cast<size_t>(A.rows()), block_of_.size());
  THROW_CHECK_EQ(static_cast<size_t>(A.cols()), block_of_.size());

  // Hand the values to the parts, in the order in which AnalyzePattern read
  // them.
  for (const std::unique_ptr<Block>& block : blocks_) {
    block->cursor = 0;
  }
  for (int col = 0; col < static_cast<int>(A.cols()); ++col) {
    Block& block = *blocks_[block_of_[col]];
    for (Eigen::SparseMatrix<double>::InnerIterator it(A, col); it; ++it) {
      if (it.row() >= col) {
        THROW_CHECK_LT(block.cursor, block.lower.nonZeros());
        THROW_CHECK_EQ(block.lower.innerIndexPtr()[block.cursor],
                       local_of_[it.row()]);
        block.lower.valuePtr()[block.cursor] = it.value();
        block.cursor += 1;
      }
    }
  }
  for (const std::unique_ptr<Block>& block : blocks_) {
    THROW_CHECK_EQ(block->cursor, block->lower.nonZeros());
  }

  const int num_blocks = static_cast<int>(blocks_.size());
  const int num_threads = num_threads_;
  std::vector<char> success(blocks_.size(), 0);
#pragma omp parallel for schedule(dynamic) num_threads(num_threads)
  for (int i = 0; i < num_blocks; ++i) {
    success[i] = blocks_[i]->Factorize() ? 1 : 0;
  }
  return std::all_of(
      success.begin(), success.end(), [](const char s) { return s != 0; });
}

bool SparseCholeskyWithFallbackSolver::Factorize(
    const Eigen::SparseMatrix<double>& A) {
  if (!use_ldlt_) {
    if (FactorizeBlocks(A)) {
      return true;
    }
    LOG(WARNING) << "Cholesky factorization failed; falling back to "
                    "simplicial LDLT for ill-conditioned system.";
    ldlt_.analyzePattern(A);
    use_ldlt_ = true;
  }
  ldlt_.factorize(A);
  return ldlt_.info() == Eigen::Success;
}

bool SparseCholeskyWithFallbackSolver::Compute(
    const Eigen::SparseMatrix<double>& A) {
  AnalyzePattern(A);
  return Factorize(A);
}

bool SparseCholeskyWithFallbackSolver::Solve(const Eigen::VectorXd& b,
                                             Eigen::VectorXd* x) const {
  THROW_CHECK_NOTNULL(x);
  if (use_ldlt_) {
    x->noalias() = ldlt_.solve(b);
    return ldlt_.info() == Eigen::Success;
  }
  THROW_CHECK_EQ(static_cast<size_t>(b.size()), block_of_.size());
  Eigen::VectorXd solution(b.size());
  const int num_blocks = static_cast<int>(blocks_.size());
  const int num_threads = num_threads_;
#pragma omp parallel for schedule(dynamic) num_threads(num_threads)
  for (int i = 0; i < num_blocks; ++i) {
    blocks_[i]->Solve(b, &solution);
  }
  x->swap(solution);
  return true;
}

}  // namespace colmap
