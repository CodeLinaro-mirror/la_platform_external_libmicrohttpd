# SYNOPSIS
#
#   MHD_FIND_ADD_CC_LDFLAG([VARIABLE-TO-EXTEND],
#                         [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
# DESCRIPTION
#
#   Test each candidate in order by compiling and linking a small program.
#   Place the candidate after the flags in VARIABLE-TO-EXTEND, which defaults
#   to LDFLAGS. When testing with a separate variable, put its flags and the
#   candidate before LDFLAGS.
#
#   The flag is accepted if compilation and linking with it succeed without
#   warnings.
#   If checks with and without the flag both give warnings, the flag is accepted.
#   Append the first accepted flag to VARIABLE-TO-EXTEND.
#
#   Example usage:
#
#     MHD_FIND_ADD_CC_LDFLAG([additional_LDFLAGS],
#                            [-Wl,--strip-all], [-Wl,--strip-debug])
#
# LICENSE
#
#   Copyright (c) 2022 Karlson2k (Evgeny Grin) <k2k@narod.ru>
#
#   Copying and distribution of this file, with or without modification, are
#   permitted in any medium without royalty provided the copyright notice
#   and this notice are preserved. This file is offered as-is, without any
#   warranty.

#serial 3

AC_DEFUN([MHD_FIND_ADD_CC_LDFLAG],[dnl
_MHD_FIND_ADD_CC_XFLAG([[LDFLAGS]],[],[],$@)])
