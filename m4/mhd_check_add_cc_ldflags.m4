# SYNOPSIS
#
#   MHD_CHECK_ADD_CC_LDFLAGS([FLAGS-TO-TEST], [VARIABLE-TO-EXTEND])
#
# DESCRIPTION
#
#   Test each flag from the whitespace-separated FLAGS-TO-TEST separately,
#   in order, by compiling and linking a small program. Place the flag after
#   the flags in VARIABLE-TO-EXTEND, which defaults to LDFLAGS.
#   When testing with a separate variable, put its flags and the candidate
#   before LDFLAGS.
#
#   A flag is accepted if compilation and linking with it succeed without
#   warnings.
#   If checks with and without the flag both give warnings, the flag is accepted.
#
#   Append every accepted flag to VARIABLE-TO-EXTEND.
#
#   Example usage:
#
#     MHD_CHECK_ADD_CC_LDFLAGS([-Wl,--strip-all -Wl,--fatal-warnings],
#                              [additional_LDFLAGS])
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

AC_DEFUN([MHD_CHECK_ADD_CC_LDFLAGS],[dnl
m4_foreach_w([test_flag],[$1],
[MHD_CHECK_ADD_CC_LDFLAG([test_flag],[$2])
])dnl
])
