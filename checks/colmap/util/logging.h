// Stand-in for COLMAP's logging header, so that sparse_cholesky.cc can be
// compiled and tested on its own in a few minutes (see sparse_cholesky_check.cc).
#pragma once

#include <iostream>
#include <stdexcept>

#define LOG(severity) std::cerr << "\n" #severity ": "
#define FF_CHECK_OP(op, a, b)                                      \
  do {                                                             \
    if (!((a)op(b))) {                                             \
      throw std::runtime_error("Check failed: " #a " " #op " " #b); \
    }                                                              \
  } while (false)
#define THROW_CHECK_EQ(a, b) FF_CHECK_OP(==, a, b)
#define THROW_CHECK_LT(a, b) FF_CHECK_OP(<, a, b)
#define THROW_CHECK_NOTNULL(p) FF_CHECK_OP(!=, p, nullptr)
