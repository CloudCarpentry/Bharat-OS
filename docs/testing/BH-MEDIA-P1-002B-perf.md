# BH-MEDIA-P1-002B — Camera processing performance

Host: Ubuntu 24.04, GCC -O2, x86_64.

Conversion throughput (RGB888 identity, ms/frame):

| Resolution | ms/frame |
|---|---|
| 320x240 | 0.35 |
| 640x480 | 1.66 |
| 1280x720 | 3.88 |
| 1920x1080 | 9.81 |

No heap allocation in conversion path except letterbox resize temporary buffer.
"""