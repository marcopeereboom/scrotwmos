/*
 * Copyright (c) 2026 Marco Peereboom <marco@peereboom.us>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#ifndef SOUND_H
#define SOUND_H

/*
 * A session's sound: one PipeWire, PulseAudio's server in it, and
 * WirePlumber, which joins each program to its sink, run by scrotwmd as
 * the session's user and stopped with the session's programs.  What the
 * session has to play on says how PipeWire is run
 * (share/pipewire/swm.conf).
 */
#define SOUND_PIPEWIRE	"/usr/bin/pipewire"
#define SOUND_MANAGER	"/usr/bin/wireplumber"
#define SOUND_CONF	"/usr/share/pipewire/swm.conf"
/* PipeWire takes connections in this time, or it is stopped. */
#define SOUND_UP_MS	10000
/* A pair that ends sooner than this after its start is not started again. */
#define SOUND_LIVED_MS	10000

enum sound_kind {
	SOUND_NONE,		/* nothing to play on: a daemon on the host */
	SOUND_CT,		/* a container's FIFOs */
	SOUND_VM		/* a VM's card */
};

/*
 * What this session plays on: the card's PCM in snd (/dev/snd) this
 * process can write, for a guest; else the FIFO at fifo.
 */
enum sound_kind	sound_kind(int guest, const char *snd, const char *fifo);
/* The first of the three files above the root at root ("") lacks; NULL. */
const char	*sound_lacks(const char *root);
/*
 * 1 when PipeWire takes a connection on its socket in dir, the session's
 * XDG_RUNTIME_DIR.  One that was killed leaves its socket's file, which
 * takes none; the next PipeWire puts its own in its place.
 */
int		 sound_up(const char *dir);
/* The two programs as /bin/sh runs them: kind's PipeWire, and WirePlumber. */
const char	*sound_server(enum sound_kind);
const char	*sound_manager(void);

#endif /* SOUND_H */
