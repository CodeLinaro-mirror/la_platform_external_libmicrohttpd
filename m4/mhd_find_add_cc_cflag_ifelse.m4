# SYNOPSIS
#
#   MHD_FIND_ADD_CC_CFLAG_IFELSE([ACTION-IF-FOUND], [ACTION-IF-NOT-FOUND],
#                                [VARIABLE-TO-EXTEND],
#                                [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
# DESCRIPTION
#
#   Test each candidate in order by compiling and linking a small program.
#   Place the candidate after the flags in VARIABLE-TO-EXTEND, which defaults
#   to CFLAGS. When testing with a separate variable, put its flags and the
#   candidate before CFLAGS.
#
#   The flag is accepted if compilation and linking with it succeed without
#   warnings.
#   If checks with and without the flag both give warnings, the flag is accepted.
#   Append the first accepted flag to VARIABLE-TO-EXTEND.
#
#   Run ACTION-IF-FOUND after adding the selected flag. If every candidate
#   fails, run ACTION-IF-NOT-FOUND.
#   In ACTION-IF-FOUND, the shell variable mhd_cc_found_flag holds the
#   selected flag. Pass "$mhd_cc_found_flag" to shell functions that need it.
#
#   Example usage:
#
#     MHD_FIND_ADD_CC_CFLAG_IFELSE([AC_MSG_NOTICE([Enabled debug information])],
#                                  [],
#                                  [additional_CFLAGS],
#                                  [-ggdb3], [-g3], [-ggdb], [-g])
#
#   Note: When generating configure, Autoconf expands the M4 macro
#   mhd_cc_found_flag to a shell variable name unique to each search.
#
# LICENSE
#
#   Copyright (c) 2022 Karlson2k (Evgeny Grin) <k2k@narod.ru>
#
#   Copying and distribution of this file, with or without modification, are
#   permitted in any medium without royalty provided the copyright notice
#   and this notice are preserved. This file is offered as-is, without any
#   warranty.

#serial 2

AC_DEFUN([MHD_FIND_ADD_CC_CFLAG_IFELSE],[dnl
_MHD_FIND_ADD_CC_XFLAG([[CFLAGS]],$@)])
