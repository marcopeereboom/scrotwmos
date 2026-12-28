#!/bin/sh
#
# Copyright (c) 2026 Marco Peereboom <marco@peereboom.us>
#
# Permission to use, copy, modify, and distribute this software for any
# purpose with or without fee is hereby granted, provided that the above
# copyright notice and this permission notice appear in all copies.
#
# THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
# WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
# MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
# ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
# WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
# ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
# OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
#
# snd_session.sh -- the user's program in check-sound's two session legs
# (test_sound_boot.sh): it runs in the session, as its user, and plays
# and records by the programs a user has.  It says each step on its
# output, "sess: <step>: rc <n>".
#
S=/usr/local/share
W=$(mktemp -d /tmp/snd.XXXXXX) || exit 1
RAW="--raw --rate=48000 --channels=2 --format=s16"

say() { echo "sess: $*"; }
# The session's sink there, 15 s at most; not PulseAudio's own null one.
sink() {
	_n=0
	until pactl get-default-sink 2> /dev/null | grep -q '^swm-sound$'; do
		_n=$((_n + 1))
		[ $_n -lt 75 ] || return 1
		sleep 0.2
	done
}
alsa() { aplay -q -t raw -f S16_LE -r 48000 -c 2 "$1"; }

say "uid $(id -u)"
sink; say "sink: rc $?"

# One alone, then two at once, by three interfaces.
alsa $S/t1000.raw; say "alsa: rc $?"
# shellcheck disable=SC2086 # words
paplay $RAW $S/t500.raw & _p=$!
# shellcheck disable=SC2086 # words
pw-play $RAW $S/t1000.raw; say "pipewire: rc $?"
wait $_p; say "pulse: rc $?"

arecord -q -d 3 -f S16_LE -r 48000 -c 2 "$W/mic.wav"; say "record: rc $?"
say "heard: $(/usr/local/bin/wavpeak "$W/mic.wav")"

# Firefox, no window, plays what was recorded.
mkdir "$W/ff"
echo 'user_pref("media.autoplay.default", 0);' > "$W/ff/user.js"
echo '<audio autoplay src="mic.wav"></audio>' > "$W/mic.html"
HOME=$W timeout 90 firefox --headless --no-remote --profile "$W/ff" \
    "file://$W/mic.html" > "$W/ff.log" 2>&1 &
_p=$!
# Its stream there, 60 s at most (a slow host); then the three seconds.
_n=0
until pactl list short sink-inputs 2> /dev/null | grep -q . ||
    [ $_n -ge 300 ]; do
	_n=$((_n + 1))
	sleep 0.2
done
say "firefox plays: after $_n looks"
sleep 8
kill "$_p"
wait "$_p"
say "firefox: rc $?"
tail -3 "$W/ff.log"

# PipeWire killed once it has run 10 s: said, and back.
sleep 3
kill -9 "$(pidof pipewire)"; say "killed: rc $?"
sleep 1
sink; say "sink again: rc $?"
alsa $S/t1000.raw; say "alsa again: rc $?"

# Killed as it starts again: said, and not started a third time.
kill -9 "$(pidof pipewire)"; _k=$?; say "killed again: rc $_k"
sleep 3
[ $_k -eq 0 ] && [ -z "$(pidof pipewire wireplumber)" ]
say "none left: rc $?"
rm -r "$W"
