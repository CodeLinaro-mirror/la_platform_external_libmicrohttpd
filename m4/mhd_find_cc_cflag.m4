# SYNOPSIS
#
#   MHD_FIND_CC_CFLAG([ACTION-IF-FOUND], [ACTION-IF-NOT-FOUND],
#                     [FLAGS-VARIABLE],
#                     [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
# DESCRIPTION
#
#   Check the C compiler flags in order using the compile and link test
#   from MHD_CHECK_CC_CFLAG. Stop at the first supported flag.
#   If FLAGS-VARIABLE is empty or names CFLAGS, test the flag after CFLAGS.
#   Otherwise test with FLAGS-VARIABLE, the candidate flag and CFLAGS in
#   that order. The original flags are restored before either action runs.
#   If every candidate fails, run ACTION-IF-NOT-FOUND.
#   In ACTION-IF-FOUND, the shell variable mhd_cc_found_flag holds the
#   selected flag. Pass "$mhd_cc_found_flag" to shell functions that need it.
#
#   Example usage:
#
#     MHD_FIND_CC_CFLAG([debug_flag="$mhd_cc_found_flag"], [debug_flag=""],
#                       [CFLAGS_ac], [-ggdb3], [-g3], [-g])
#
#   Note: When generating configure, Autoconf expands the M4 macro
#   mhd_cc_found_flag to a shell variable name unique to each search.
#
# LICENSE
#
#   Copyright (c) 2026 Karlson2k (Evgeny Grin)
#
#   Copying and distribution of this file, with or without modification, are
#   permitted in any medium without royalty provided the copyright notice
#   and this notice are preserved. This file is offered as-is, without any
#   warranty.

#serial 1

AC_DEFUN([MHD_FIND_CC_CFLAG],[dnl
_MHD_FIND_CC_XFLAG([[CFLAGS]],$@)])

# SYNOPSIS
#
#   _MHD_FIND_CC_XFLAG([CFLAGS|LDFLAGS],
#                      [ACTION-IF-FOUND], [ACTION-IF-NOT-FOUND],
#                      [FLAGS-VARIABLE],
#                      [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
AC_DEFUN([_MHD_FIND_CC_XFLAG],[dnl
_MHD_FIND_CC_XFLAG_CONDITION([$1],[$2],[$3],[],m4_shift3($@))])
