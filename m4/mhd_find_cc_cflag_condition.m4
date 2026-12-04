# SPDX-License-Identifier: FSFAP
#
# SYNOPSIS
#
#   MHD_FIND_CC_CFLAG_CONDITION([ACTION-IF-FOUND], [ACTION-IF-NOT-FOUND],
#                               [CONDITION-CHECK], [FLAGS-VARIABLE],
#                               [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
# DESCRIPTION
#
#   Test each candidate as in MHD_FIND_CC_CFLAG. For each supported flag,
#   restore CFLAGS and run CONDITION-CHECK with the candidate in the shell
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
#     MHD_FIND_CC_CFLAG_CONDITION([debug_flag="$mhd_cc_found_flag"], [],
#       [AS_IF([test "$enable_gdb_extensions" = no && test "$mhd_cc_found_flag" = -ggdb3],
#              [mhd_cc_found_flag=])],
#       [CFLAGS_ac], [-ggdb3], [-g3], [-g])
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

AC_DEFUN([MHD_FIND_CC_CFLAG_CONDITION],[dnl
_MHD_FIND_CC_XFLAG_CONDITION([[CFLAGS]],$@)])


# Helper macros
m4_define([_mhd_find_cc_serial], [0])dnl counter macro
m4_define([_mhd_find_cc_next_id],
[m4_defn([_mhd_find_cc_serial])m4_define([_mhd_find_cc_serial],m4_incr(_mhd_find_cc_serial))])

# SYNOPSIS
#
#   _MHD_FIND_CC_XFLAG_CONDITION([CFLAGS|LDFLAGS],
#                                [ACTION-IF-FOUND], [ACTION-IF-NOT-FOUND],
#                                [CONDITION-CHECK],
#                                [FLAGS-VARIABLE],
#                                [FLAG1-TO-TEST], [FLAG2-TO-TEST], ...)
#
#   CONDITION-CHECK runs for each candidate the compiler accepts. It can
#   clear mhd_cc_found_flag to continue the search with the next candidate.
#
AC_DEFUN([_MHD_FIND_CC_XFLAG_CONDITION],[dnl
  AC_PREREQ([2.64])dnl for m4_ifnblank
  AC_LANG_ASSERT([C])dnl
  m4_if(m4_eval([$# >= 6]), [0], [m4_fatal([$0: Macro must have at least six parameters])])dnl
  m4_ifblank([$6],[m4_fatal([$0: Sixth macro argument must not be empty])])dnl
  m4_bmatch(_mhd_norm_expd([$1]), [^\(CFLAGS\|LDFLAGS\)$],[],dnl
   [m4_fatal([$0: First macro argument must be either 'CFLAGS' or 'LDFLAGS'; got ']_mhd_norm_expd([$1])['])])dnl
  AS_VAR_PUSHDEF([mhd_cc_found_flag], [mhd_cc_FOUND_FLAG_]_mhd_find_cc_next_id)dnl
  AS_UNSET([mhd_cc_found_flag])
  m4_foreach([mhd_flag], m4_dquote(m4_shiftn([5],$@)),
    [m4_ifnblank(m4_defn([mhd_flag]),
      [AS_IF([test -z "${mhd_cc_found_flag}"],
        [_MHD_CHECK_CC_XFLAG(m4_defn([mhd_flag]),m4_default_nblank([$5],[$1]),
          [mhd_cc_found_flag="_mhd_norm_expd(m4_defn([mhd_flag]))"m4_ifnblank([$4],[
           m4_pushdef([MHD_CC_FOUND_FLAG_NAME],_mhd_norm_expd(m4_defn([mhd_flag])))dnl
           $4
           m4_popdef([MHD_CC_FOUND_FLAG_NAME])])],[],[$1])])
      ])])dnl
  m4_ifnblank([$2$3],[AS_IF([test -n "${mhd_cc_found_flag}"],[$2],[$3])])
  AS_UNSET([mhd_cc_found_flag])
  AS_VAR_POPDEF([mhd_cc_found_flag])dnl
])
