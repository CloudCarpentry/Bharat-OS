# SDK Native

The first-class Native Application Framework SDK for Bharat-OS.

## Scope
* Bharat app framework entry points.
* UI, windowing, and event loop APIs (strictly capability-based).
* Service registration and capability-delegation APIs.
* Background job and task lifecycles.
* Full access to native storage, media, and networking abstractions without POSIX overhead.

The initial native media player foundation accepts the bounded, unprotected BHM1
test stream (RGB565 video and PCM S16LE audio). It provides timestamp-gated
playback controls and host-test coverage; general-purpose codecs, device output,
and hardware decoding are not yet provided.
