# SYNOPSIS
#
#   MHD_CHECK_CC_LDFLAG([FLAG-TO-TEST], [PREPEND-VARIABLE],
#                       [ACTION-IF-SUPPORTED], [ACTION-IF-NOT-SUPPORTED])
#
# DESCRIPTION
#
#   Check whether the C compiler accepts FLAG-TO-TEST in LDFLAGS when linking
#   a small program. Run ACTION-IF-SUPPORTED on success or
#   ACTION-IF-NOT-SUPPORTED on failure.
#
#   By default, place FLAG-TO-TEST before LDFLAGS. If PREPEND-VARIABLE names
#   another variable, place its flags first. If it names LDFLAGS itself,
#   append FLAG-TO-TEST for this test.
#
#   The flag is accepted if compilation and linking with it succeed without
#   warnings.
#   If checks with and without the flag both give warnings, the flag is accepted.
#
#   Example usage:
#
#     MHD_CHECK_CC_LDFLAG([-pie], [additional_LDFLAGS],
#                         [additional_LDFLAGS="${additional_LDFLAGS} -pie"])
#
#   A cache value of yes or no supplies the result without running the test.
#   This example marks -pie as unsupported.
#
#     ./configure mhd_cv_cc_lfl_supp__pie=no
#
# LICENSE
#
#   Copyright (c) 2022-2026 Karlson2k (Evgeny Grin)
#
#   Copying and distribution of this file, with or without modification, are
#   permitted in any medium without royalty provided the copyright notice
#   and this notice are preserved. This file is offered as-is, without any
#   warranty.

#serial 2

AC_DEFUN([MHD_CHECK_CC_LDFLAG],[dnl
_MHD_CHECK_CC_XFLAG([$1],[$2],[$3],[$4],[[LDFLAGS]])dnl
])
