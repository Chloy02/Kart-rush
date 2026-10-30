# SPDX-FileCopyrightText: 2026 Kart Rush contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Warning flags for our own targets only. Third-party code keeps its upstream
# flags and its headers are SYSTEM, so KR_WERROR never trips on code we don't own.

set(KR_WARNING_FLAGS -Wall -Wextra -Wshadow -Wno-missing-field-initializers)
if(KR_WERROR)
    list(APPEND KR_WARNING_FLAGS -Werror)
endif()

function(kr_target_warnings target)
    target_compile_options(${target} PRIVATE ${KR_WARNING_FLAGS})
endfunction()
