# SYNOPSIS
#
#   MHD_CHECK_ADD_CC_LDFLAG([FLAG-TO-TEST], [VARIABLE-TO-EXTEND],
#                           [ACTION-IF-SUPPORTED], [ACTION-IF-NOT-SUPPORTED])
#
# DESCRIPTION
#
#   Test FLAG-TO-TEST by compiling and linking a small program. Place the
#   flag after the flags in VARIABLE-TO-EXTEND, which defaults to LDFLAGS.
#   When testing with a separate variable, put its flags and the candidate
#   before LDFLAGS.
#
#   The flag is accepted if compilation and linking with it succeed without
#   warnings.
#   If checks with and without the flag both give warnings, the flag is accepted.
#
#   On success, append FLAG-TO-TEST to VARIABLE-TO-EXTEND and run
#   ACTION-IF-SUPPORTED. If the flag is rejected, run ACTION-IF-NOT-SUPPORTED.
#
#   Example usage:
#
#     MHD_CHECK_ADD_CC_LDFLAG([-pie], [additional_LDFLAGS])
#
#
# LICENSE
#
#   Copyright (c) 2022 Karlson2k (Evgeny Grin) <k2k@narod.ru>
#
#   Copying and distribution of this file, with or without modification, are
#   permitted in any medium without royalty provided the copyright notice
#   and this notice are preserved. This file is offered as-is, without any
#   warranty.

#serial 1

AC_DEFUN([MHD_CHECK_ADD_CC_LDFLAG],[dnl
_MHD_CHECK_ADD_CC_XFLAG([$1],[$2],[$3],[$4],[[LDFLAGS]])dnl
])
