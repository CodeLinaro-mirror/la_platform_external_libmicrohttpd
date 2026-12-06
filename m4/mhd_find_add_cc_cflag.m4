# SYNOPSIS
#
#   MHD_FIND_ADD_CC_CFLAG([VARIABLE-TO-EXTEND],
#                         [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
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
#   Example usage:
#
#     MHD_FIND_ADD_CC_CFLAG([additional_CFLAGS],
#                           [-ggdb3], [-g3], [-ggdb], [-g])
#
# LICENSE
#
#   Copyright (c) 2022-2026 Karlson2k (Evgeny Grin)
#
#   Copying and distribution of this file, with or without modification, are
#   permitted in any medium without royalty provided the copyright notice
#   and this notice are preserved. This file is offered as-is, without any
#   warranty.

#serial 4

AC_DEFUN([MHD_FIND_ADD_CC_CFLAG],[dnl
_MHD_FIND_ADD_CC_XFLAG([[CFLAGS]],[],[],$@)])


# SYNOPSIS
#
#   _MHD_FIND_ADD_CC_XFLAG([CFLAGS|LDFLAGS],
#                          [ACTION-IF-FOUND], [ACTION-IF-NOT-FOUND],
#                          [VARIABLE-TO-EXTEND],
#                          [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
AC_DEFUN([_MHD_FIND_ADD_CC_XFLAG],[dnl
  _MHD_FIND_CC_XFLAG([$1],
    [MHD_APPEND_FLAG_TO_VAR(m4_default_nblank([$4],[$1]), [$mhd_cc_found_flag])
     $2], [$3], m4_shift3($@))dnl
])
