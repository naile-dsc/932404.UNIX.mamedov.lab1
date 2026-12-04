#!/bin/sh

trap 'exit 0' INT TERM HUP QUIT

DIR="/shared"
LOCK_FILE="$DIR/.lock"

CONTAINER_ID=$(cat /proc/sys/kernel/random/uuid 2>/dev/null || dd if=/dev/urandom bs=8 count=1 2>/dev/null | od -An -tx1 | tr -d ' \n')
COUNTER=0

exec 9>>"$LOCK_FILE"

while true; do
    flock -x 9

    i=1
    while true; do
        NAME=$(printf "%03d" "$i")
        TARGET="$DIR/$NAME"
        if [ ! -e "$TARGET" ]; then
            COUNTER=$((COUNTER + 1))
            printf "%s %s\n" "$CONTAINER_ID" "$COUNTER" > "$TARGET"
            break
        fi
        i=$((i + 1))
    done

    flock -u 9

    sleep 1
    rm -f "$TARGET"
    sleep 1
done
