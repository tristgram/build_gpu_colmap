// Tests cmake/clean/sparse_cholesky.{h,cc} against Eigen alone, before the long
// build starts. The first cases are COLMAP's own (sparse_cholesky_test.cc); the
// rest are the matrices rotation averaging makes: the graph of which picture
// sees which, once per axis. Prints times next to Eigen's plain sparse solver.
#include "colmap/optim/sparse_cholesky.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

#include <Eigen/Dense>

namespace {

using Sparse = Eigen::SparseMatrix<double>;
using Solver = colmap::SparseCholeskyWithFallbackSolver;

int num_failed = 0;

void Expect(const bool ok, const char* what) {
  std::cout << (ok ? "ok    " : "FAIL  ") << what << std::endl;
  num_failed += ok ? 0 : 1;
}

double Seconds(const std::chrono::steady_clock::time_point& start) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
}

Sparse Chain(const int n) {
  std::vector<Eigen::Triplet<double>> triplets;
  for (int i = 0; i + 1 < n; ++i) {
    triplets.emplace_back(i, i + 1, -1);
    triplets.emplace_back(i + 1, i, -1);
    triplets.emplace_back(i, i, 1);
    triplets.emplace_back(i + 1, i + 1, 1);
  }
  triplets.emplace_back(0, 0, 1);
  Sparse A(n, n);
  A.setFromTriplets(triplets.begin(), triplets.end());
  return A;
}

// num_axes copies of a weighted view graph. Every picture is linked to the next
// num_near ones and to num_far random ones. With coupled set, the axes are tied
// together, as they are with gravity.
Sparse ViewGraph(const int num_images,
                 const int num_near,
                 const int num_far,
                 const bool coupled,
                 const unsigned seed) {
  const int num_axes = 3;
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int> image(0, num_images - 1);
  // Weights differ from call to call; the links depend on the sizes only.
  std::mt19937 weight_rng(seed + 1000);
  std::uniform_real_distribution<double> weight(0.05, 20.0);
  std::vector<Eigen::Triplet<double>> triplets;
  const auto add = [&](const int i, const int j, const double w) {
    for (int a = 0; a < num_axes; ++a) {
      const int row = num_axes * i + a;
      const int col = num_axes * j + a;
      triplets.emplace_back(row, col, -w);
      triplets.emplace_back(col, row, -w);
      triplets.emplace_back(row, row, w);
      triplets.emplace_back(col, col, w);
    }
  };
  for (int i = 0; i < num_images; ++i) {
    for (int j = i + 1; j <= std::min(i + num_near, num_images - 1); ++j) {
      add(i, j, weight(weight_rng));
    }
    for (int k = 0; k < num_far; ++k) {
      const int j = image(rng);
      if (i != j) {
        add(i, j, weight(weight_rng));
      }
    }
  }
  for (int a = 0; a < num_axes; ++a) {
    triplets.emplace_back(a, a, 1);
  }
  if (coupled) {
    for (int i = 0; i < num_images; ++i) {
      for (int a = 0; a < num_axes; ++a) {
        for (int b = 0; b < num_axes; ++b) {
          triplets.emplace_back(
              num_axes * i + a, num_axes * i + b, a == b ? 0.3 : 0.1);
        }
      }
    }
  }
  Sparse A(num_axes * num_images, num_axes * num_images);
  A.setFromTriplets(triplets.begin(), triplets.end());
  return A;
}

double RelativeError(const Sparse& A,
                     const Eigen::VectorXd& x,
                     const Eigen::VectorXd& b) {
  return (A * x - b).norm() / b.norm();
}

void CheckGraph(const char* what,
                const int num_images,
                const int num_near,
                const int num_far,
                const bool coupled) {
  const Sparse A = ViewGraph(num_images, num_near, num_far, coupled, 1);
  const Eigen::VectorXd b = Eigen::VectorXd::Random(A.rows());

  auto start = std::chrono::steady_clock::now();
  Eigen::SimplicialLLT<Sparse> plain;
  plain.analyzePattern(A);
  plain.factorize(A);
  const Eigen::VectorXd x_plain = plain.solve(b);
  const double plain_seconds = Seconds(start);

  Solver solver;
  start = std::chrono::steady_clock::now();
  solver.AnalyzePattern(A);
  const double analyze_seconds = Seconds(start);
  start = std::chrono::steady_clock::now();
  bool ok = solver.Factorize(A);
  const double factorize_seconds = Seconds(start);
  start = std::chrono::steady_clock::now();
  Eigen::VectorXd x;
  ok = ok && solver.Solve(b, &x);
  const double solve_seconds = Seconds(start);

  ok = ok && RelativeError(A, x, b) < 1e-6 &&
       (x - x_plain).norm() < 1e-5 * x_plain.norm();

  // Same links, other values, as from one round of averaging to the next.
  Sparse A2 = A;
  for (int i = 0; i < A2.cols(); ++i) {
    A2.coeffRef(i, i) *= 1.5;
  }
  Eigen::VectorXd x2;
  ok = ok && solver.Factorize(A2) && solver.Solve(b, &x2) &&
       RelativeError(A2, x2, b) < 1e-6;

  Expect(ok, what);
  std::cout << "      " << num_images << " pictures: plain sparse "
            << plain_seconds << " s; ours analyze " << analyze_seconds
            << " s, factorize " << factorize_seconds << " s, solve "
            << solve_seconds << " s" << std::endl;
}

}  // namespace

int main() {
  Eigen::VectorXd x;
  {
    Sparse A(3, 3);
    A.insert(0, 0) = 2;
    A.insert(1, 1) = 3;
    A.insert(2, 2) = 4;
    Solver solver;
    const bool ok = solver.Compute(A) &&
                    solver.Solve(Eigen::Vector3d(2, 6, 12), &x) &&
                    (x - Eigen::Vector3d(1, 2, 3)).norm() < 1e-12;
    Expect(ok, "diagonal, matrix not compressed");
  }
  {
    Sparse A(2, 2);
    A.insert(0, 0) = 1;
    A.insert(0, 1) = 1;
    A.insert(1, 0) = 1;
    A.insert(1, 1) = 1;
    Solver solver;
    Expect(!solver.Compute(A), "singular matrix is refused");
    for (int i = 0; i < 2; ++i) {
      A.coeffRef(i, i) += 1e-6;
    }
    const bool ok = solver.Compute(A) &&
                    solver.Solve(Eigen::Vector2d(2, 2), &x) && x.allFinite();
    Expect(ok, "a small ridge makes it solvable, same solver used again");
  }
  {
    Sparse A(3, 3);
    A.insert(0, 0) = 1;
    A.insert(1, 1) = 1;
    A.insert(2, 2) = -1e-20;
    Solver solver;
    const bool ok = solver.Compute(A) &&
                    solver.Solve(Eigen::Vector3d(2, 3, -5e-20), &x) &&
                    (x - Eigen::Vector3d(2, 3, 5)).norm() < 1e-10;
    Expect(ok, "indefinite matrix falls back to LDLT");
  }
  {
    Sparse A = Chain(1000);
    const Eigen::VectorXd b = Eigen::VectorXd::Random(A.rows());
    Solver solver;
    bool ok = solver.Compute(A) && solver.Solve(b, &x) && x.allFinite() &&
              (A * x - b).norm() < 1e-6;
    Expect(ok, "long chain, badly conditioned");
    A.coeffRef(500, 500) = std::numeric_limits<double>::quiet_NaN();
    ok = !solver.Factorize(A) || !solver.Solve(b, &x) || !x.allFinite();
    Expect(ok, "a value that is not a number is not hidden");
  }

  CheckGraph("sparse graph, a long walk", 3000, 5, 0, false);
  CheckGraph("sparse graph with some loops", 1000, 8, 1, false);
  CheckGraph("dense graph, a room", 600, 40, 40, false);
  CheckGraph("dense graph, axes tied together", 300, 30, 30, true);
  CheckGraph("large dense graph", 1500, 40, 40, false);

  std::cout << (num_failed == 0 ? "All passed" : "FAILED") << std::endl;
  return num_failed == 0 ? 0 : 1;
}
