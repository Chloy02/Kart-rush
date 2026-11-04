# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Warning flags for our own targets only. Third-party code keeps its upstream
# flags and its headers are SYSTEM, so KR_WERROR never trips on code we don't own.

# Two flags for the simulation's determinism: -Wdouble-promotion catches a float silently widened to double,
# which changes the arithmetic, and -Wfloat-conversion catches a real silently narrowed to an integer (undefined
# behaviour when it does not fit) or to a smaller float. Either has to be written as an explicit cast.
set(KR_WARNING_FLAGS -Wall -Wextra -Wshadow -Wdouble-promotion -Wfloat-conversion -Wno-missing-field-initializers)
if(KR_WERROR)
    list(APPEND KR_WARNING_FLAGS -Werror)
endif()

function(kr_target_warnings target)
    target_compile_options(${target} PRIVATE ${KR_WARNING_FLAGS})
endfunction()
