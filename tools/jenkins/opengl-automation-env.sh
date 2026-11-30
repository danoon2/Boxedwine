#!/bin/bash
# Source on Linux workers before hidden-window GL or headless hardware WebGL.
# Jenkins launched over SSH may not inherit the desktop's X11 credentials.
if [[ $(uname -s) == Linux ]]; then
    export DISPLAY=${DISPLAY:-:0}
    export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
    # The native reference images were qualified through X11/XWayland. A
    # desktop-launched Jenkins agent can otherwise select Wayland; on the ARM
    # worker SDL then reports no displays before the guest even starts.
    export SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-x11}
    if [[ -z ${XAUTHORITY:-} ]]; then
        if [[ -f "$HOME/.Xauthority" ]]; then
            export XAUTHORITY="$HOME/.Xauthority"
        else
            # KDE/Asahi creates a session-specific authority filename.
            shopt -s nullglob
            boxedwine_xauth_files=("$XDG_RUNTIME_DIR"/xauth_*)
            shopt -u nullglob
            if [[ ${#boxedwine_xauth_files[@]} -eq 1 ]]; then
                export XAUTHORITY=${boxedwine_xauth_files[0]}
            fi
            unset boxedwine_xauth_files
        fi
    fi
fi
