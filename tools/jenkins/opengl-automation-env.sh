#!/bin/bash
# Source on Linux workers before hidden-window GL or headless hardware WebGL.
# Jenkins launched over SSH may not inherit the desktop's X11 credentials.
if [[ $(uname -s) == Linux ]]; then
    export DISPLAY=${DISPLAY:-:0}
    export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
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
