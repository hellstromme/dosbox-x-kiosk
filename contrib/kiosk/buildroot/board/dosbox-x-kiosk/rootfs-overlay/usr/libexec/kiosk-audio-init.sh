#!/bin/sh
# Picks the sound card for the session and unmutes it. Runs as root from kiosk-session-wrapper.sh.
#
# HDA codecs come up muted (and a laptop's HDMI/DisplayPort audio often takes card 0), so with
# the fixed "hw:0,0" and no unmute a game plays into a muted or unplugged output. This script:
# 1. prints the number of the first card that is not an HDMI/DisplayPort output (else the first
#    card, else 0): the wrapper exports it as KIOSK_ALSA_CARD, which /etc/asound.conf reads;
# 2. sets the usual playback controls of every card to full volume and unmuted. The games'
#    own volume is the emulator's mixer.
# Its diagnostics go to /run/kiosk-audio.log.

LOG=/run/kiosk-audio.log
CARD=""
FIRST=""

{
    echo "kiosk-audio-init: cards:"
    cat /proc/asound/cards 2>&1
} > "$LOG" 2>&1

# Lines look like " 0 [PCH            ]: HDA-Intel - HDA Intel PCH"
while read -r num rest; do
    case "$num" in
        ''|*[!0-9]*) continue ;;
    esac
    [ -z "$FIRST" ] && FIRST="$num"
    case "$rest" in
        *HDMI*|*hdmi*|*DisplayPort*|*"DP"*) continue ;;
    esac
    if [ -z "$CARD" ]; then CARD="$num"; fi
done < /proc/asound/cards 2>/dev/null

[ -z "$CARD" ] && CARD="$FIRST"
[ -z "$CARD" ] && CARD=0

if command -v amixer >/dev/null 2>&1; then
    for card_dir in /proc/asound/card[0-9]*; do
        [ -d "$card_dir" ] || continue
        n="${card_dir#/proc/asound/card}"
        amixer -c "$n" scontrols 2>/dev/null | sed -n "s/^Simple mixer control '\(.*\)',\([0-9]*\)$/\1|\2/p" |
        while read -r entry; do
            ctl="${entry%|*}"; idx="${entry##*|}"
            case "$ctl" in
                Master|Speaker|Headphone|PCM|Front|"Line Out"|Surround|Center|LFE|Side|Digital|"Master Mono"|"Speaker Front"|"Headphone Front")
                    amixer -c "$n" -q sset "$ctl,$idx" 100% unmute >> "$LOG" 2>&1 || true ;;
            esac
        done
        amixer -c "$n" -q sset "Auto-Mute Mode" Enabled >> "$LOG" 2>&1 || true
    done
fi

echo "kiosk-audio-init: using card $CARD" >> "$LOG"
echo "$CARD"
exit 0
