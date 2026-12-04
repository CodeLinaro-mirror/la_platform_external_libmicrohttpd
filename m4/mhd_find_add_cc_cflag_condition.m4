# SPDX-License-Identifier: FSFAP
#
# SYNOPSIS
#
#   MHD_FIND_ADD_CC_CFLAG_CONDITION([CONDITION-CHECK], [VARIABLE-TO-EXTEND],
#                                   [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
# DESCRIPTION
#
#   Test the C compiler flags in order and append the first one accepted
#   by both the compiler and CONDITION-CHECK to VARIABLE-TO-EXTEND.
#   An empty VARIABLE-TO-EXTEND defaults to CFLAGS.
#
#   For each supported flag, restore CFLAGS and run CONDITION-CHECK with the
#   candidate in the shell variable mhd_cc_found_flag. Clear it to try the
#   next candidate or leave it unchanged to select the flag. An empty
#   CONDITION-CHECK accepts the first supported flag. If all candidates are
#   rejected, VARIABLE-TO-EXTEND keeps its original value.
#
#   Within CONDITION-CHECK, the M4 macro MHD_CC_FOUND_FLAG_NAME expands to
#   the current candidate flag, which may contain commas. Ensure the expansion
#   is M4-quoted when it must be passed as a single argument.
#
#   Example usage:
#
#     MHD_FIND_ADD_CC_CFLAG_CONDITION(
#       [AS_IF([test "$enable_gdb_extensions" = no && test "$mhd_cc_found_flag" = -ggdb3],
#              [mhd_cc_found_flag=])],
#       [CFLAGS_ac], [-ggdb3], [-g3], [-g])
#
#   Note: When generating configure, Autoconf expands the M4 macro
#   mhd_cc_found_flag to a shell variable name unique to this search.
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

AC_DEFUN([MHD_FIND_ADD_CC_CFLAG_CONDITION],[dnl
MHD_FIND_CC_CFLAG_CONDITION(
  [MHD_APPEND_FLAG_TO_VAR(m4_default_nblank([$2],[CFLAGS]), [$mhd_cc_found_flag])],
  [], $@)])
