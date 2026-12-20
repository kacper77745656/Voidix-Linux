/* vaudio: how apps and the sound mixer talk (shared by vaudio and the ALSA plug-in the apps load).

   Every app that plays sound has one connection to vaudio (a SOCK_SEQPACKET socket, /run/vaudio/sock) and one ring of
   sample frames in shared memory that vaudio made for it (handed over with the HELLO answer). The app writes frames into
   the ring and counts them in `written`; vaudio mixes them into the speakers and counts what it took in `played`. Both
   counters only grow (they are positions in the ring modulo its size). Legacy rings use signed 16-bit stereo at 48000 Hz. New playback and monitor rings use signed 32-bit stereo at the same rate; the original messages remain supported.

   Recording uses the same kind of connection and ring, the other way round: the app starts with
   VA_HELLO_CAPTURE, vaudio writes the microphone's frames into the ring (`written` counts them) and the app reads them
   (`played` counts what it has taken). vaudio answers with an error unless the app has microphone access and the microphone is
   switched on (vpower says so in VA_MIC_FLAG), and ends the recording (`gone`) when the microphone is switched off.

   Listening to the mix (2026-12-19, for the Screen Recorder app): VA_HELLO_MONITOR asks for a ring that vaudio fills with
   exactly what it sends to the speakers, every app mixed (16-bit stereo 48000, before the volume, which the sound card
   applies). Only trusted or system clients may listen (trusted apps and root's programs), but the microphone switch does not
   matter: nothing is recorded from the room. A listener is named in /run/vaudio/recording like a recording app. It only
   gets frames while something plays: when the speakers are let go, nothing comes, and `stamp_pos` and `stamp_ns` say where
   each period belongs in time, so the app can fill the gaps with silence.

   vaudio treats everything in the ring as untrusted (the app can write all of it); the memory is sealed against
   shrinking, so reading it can never fault. */
#ifndef VAUDIO_PROTO_H
#define VAUDIO_PROTO_H
#include <stdatomic.h>
#include <stdint.h>

#define VA_SOCKET      "/run/vaudio/sock"
#define VA_PLAYING     "/run/vaudio/playing"   /* the apps that are playing now, one app name per line (read by the compositor) */
#define VA_RECORDING   "/run/vaudio/recording" /* the apps that are recording now, one app name per line ("-" = not an app); read by the shell */
#define VA_MIC_FLAG    "/run/vpower/mic"       /* "1" while the microphone is switched on (written by vpower) */
#define VA_VERSION     1
#define VA_RATE        48000
#define VA_CHANNELS    2
#define VA_FRAME32     8                       /* two signed 32-bit samples */
#define VA_FRAME       4                       /* bytes in one frame: 2 channels x 16 bits */
#define VA_MAGIC       0x56414131u
#define VA_RING_FRAMES 32768                   /* what an app asks for: about 0.7 s */
#define VA_RING_MIN    2048
#define VA_RING_MAX    48000                   /* what vaudio gives at most: 1 s */
#define VA_HDR         4096                    /* the first page of the ring holds the header; the frames follow */

struct va_ring {
	uint32_t magic;
	uint32_t frames;                           /* size of the ring in frames */
	_Atomic uint64_t written;                  /* app: frames put into the ring */
	_Atomic uint64_t played;                   /* vaudio: frames taken out of the ring */
	_Atomic uint32_t run;                      /* app: 1 = play what is in the ring; vaudio sets 0 when the ring runs dry */
	_Atomic uint32_t xrun;                     /* vaudio: 1 = the ring ran dry while playing */
	_Atomic uint32_t latency;                  /* vaudio: frames that are already in the speakers' buffer */
	_Atomic uint32_t tick_pending;             /* vaudio sets 1 when it sends a tick; the app sets 0 when it has read it */
	_Atomic uint32_t gone;                     /* vaudio, recording only: 1 = the microphone was switched off (or cannot be read); the recording is over */
	_Atomic uint32_t window;                   /* app, recording only: its sound buffer's size; vaudio never gets further ahead of the app's reads than this (0 = the whole ring) */
	/* listening to the mix only: the ring position (a `written` value) of the first frame of the latest period, and when it
	   reaches the speakers (CLOCK_MONOTONIC, ns). Written before `written` moves past that period. */
	_Atomic uint64_t stamp_pos;
	_Atomic int64_t stamp_ns;
	_Atomic uint32_t intent;                   /* 32-bit playback: started until explicitly stopped, including underruns */
};

/* One message is exactly one struct va_msg. */
enum {
	VA_HELLO = 1,    /* app -> vaudio: a = VA_VERSION, b = frames wanted in the ring */
	VA_OK    = 2,    /* vaudio -> app: a = frames in the ring, b = frames per period; carries the ring's memory (memfd) */
	VA_ERR   = 3,    /* vaudio -> app: a = errno */
	VA_KICK  = 4,    /* app -> vaudio: look at my ring (it has started) */
	VA_STOP  = 5,    /* app -> vaudio: stop taking from my ring; answered with VA_ACK once it has really stopped */
	VA_ACK   = 6,
	VA_TICK  = 7,    /* vaudio -> app: something changed in your ring (a period was taken, or it ran dry; when recording: new frames) */
	VA_HELLO_CAPTURE = 8,  /* app -> vaudio: like VA_HELLO, to record. Answered with VA_OK (frames in the ring, frames per period) or
	                          VA_ERR with EACCES (the app may not record) or ENODEV (the microphone is off). While recording `run`
	                          is the app's start switch, `xrun` means the app did not read in time (the ring overflowed). */
	VA_HELLO_MONITOR = 9,  /* app -> vaudio: like VA_HELLO_CAPTURE, to listen to the mix (what the speakers get). VA_ERR with EACCES
	                          if the app may not. */
	VA_HELLO_PLAYBACK32 = 10, /* 32-bit playback; VA_OK has the same fields */
	VA_HELLO_GUITAR = 13, /* Mustang USB capture, same mic switch and ring as recording */
	VA_MIDI_INPUT = 12, /* V-Media only. VA_OK carries a read-only raw MIDI descriptor. */
	VA_HELLO_MONITOR32 = 11,  /* 32-bit mix before device volume; same trust checks */
};

struct va_msg {
	uint32_t type, a, b;
};

#endif
