# Copy an interactive SSH session to the TV. Passwords are not echoed, so they
# do not appear; everything else on screen does.
if [ -n "$SSH_TTY" ] && [ -z "$TVMIRROR" ] && [ -t 0 ] && [ -p /run/tvmirror ] &&
        systemctl is-active --quiet tvmirror; then
    export TVMIRROR=1
    exec script -q -f -c "${SHELL:-/bin/bash} -l" /run/tvmirror
fi
