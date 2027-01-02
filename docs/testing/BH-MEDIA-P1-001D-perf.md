# BH-MEDIA-P1-001D — Host software processing results

Environment: Ubuntu, GCC -O2, x86_64.

## Fill (solid rectangle, full frame, RGBA8888)

| Resolution | ms/frame | Mpix/s | Memory |
|---|---|---|---|
| 320x240 | 0.214 | 358.1 | 307200 |
| 640x480 | 0.924 | 332.6 | 1228800 |
| 1280x720 | 2.796 | 329.6 | 3686400 |
| 1920x1080 | 7.340 | 282.5 | 8294400 |

## Opaque blit (full frame, RGBA8888)

| Resolution | ms/frame | Mpix/s |
|---|---|---|
| 320x240 | 0.135 | 567.9 |
| 640x480 | 0.729 | 421.5 |
| 1280x720 | 1.970 | 467.9 |
| 1920x1080 | 5.159 | 401.9 |

Results are host software processing measurements, not real display frame rates.
"""