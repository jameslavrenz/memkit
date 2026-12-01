#pragma once

// ETL configuration for the MemKit comparison.
//
// Both libraries are compiled with -fno-exceptions and -fno-rtti.
// ETL_THROW_EXCEPTIONS is intentionally not defined.
// ETL_NO_CHECKS is intentionally not defined.
// ETL_DEBUG is not defined: ETL_ASSERT would become aborting assert(), which
// cannot be used on the failure-path benchmarks.
//
// With exceptions off and ETL_LOG_ERRORS defined, ETL_ASSERT and
// ETL_ASSERT_OR_RETURN keep a real success-path branch. On failure, ETL logs
// through etl::error_handler::error() (no callback is installed) and
// ETL_ASSERT_OR_RETURN returns. That is the closest non-aborting equivalent
// of MemKit's status return.
//
// ETL_CHECK_PUSH_POP keeps full/empty tests on push and pop.
// ETL_CHECK_INDEX_OPERATOR routes operator[] through ETL_ASSERT, which is a
// real branch in this configuration.
//
// Caveat: some ETL mutators (unordered_map::insert, vector::emplace_back)
// use ETL_ASSERT rather than ETL_ASSERT_OR_RETURN. After the log they fall
// through. Those calls are not issued on the failure path.

#define ETL_LOG_ERRORS
#define ETL_CHECK_PUSH_POP
#define ETL_CHECK_INDEX_OPERATOR
