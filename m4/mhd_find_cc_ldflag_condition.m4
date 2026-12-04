# SPDX-License-Identifier: FSFAP
#
# SYNOPSIS
#
#   MHD_FIND_CC_LDFLAG_CONDITION([ACTION-IF-FOUND], [ACTION-IF-NOT-FOUND],
#                                [CONDITION-CHECK], [FLAGS-VARIABLE],
#                                [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
# DESCRIPTION
#
#   Test each candidate as in MHD_FIND_CC_LDFLAG. For each supported flag,
#   restore LDFLAGS and run CONDITION-CHECK with the candidate in the shell
#   variable mhd_cc_found_flag. Clear it to try the next candidate, or leave
#   it unchanged to select the flag. An empty CONDITION-CHECK accepts the
#   first supported flag.
#
#   Within CONDITION-CHECK, the M4 macro MHD_CC_FOUND_FLAG_NAME expands to
#   the current candidate flag, which may contain commas. Ensure the expansion
#   is M4-quoted when it must be passed as a single argument.
#
#   Run ACTION-IF-FOUND with the selected flag in mhd_cc_found_flag.
#   If no flag is selected, run ACTION-IF-NOT-FOUND.
#
#   Example usage:
#
#     MHD_FIND_CC_LDFLAG_CONDITION([strip_flag="$mhd_cc_found_flag"], [],
#       [AS_IF([test "$keep_symbols" = yes && test "$mhd_cc_found_flag" = -Wl,--strip-all],
#              [mhd_cc_found_flag=])],
#       [LDFLAGS_ac], [-Wl,--strip-all], [-Wl,--strip-debug])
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

AC_DEFUN([MHD_FIND_CC_LDFLAG_CONDITION],[dnl
_MHD_FIND_CC_XFLAG_CONDITION([[LDFLAGS]],$@)])
