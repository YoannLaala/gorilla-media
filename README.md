# gorilla-media

Cross-platform C++ library for reading and writing media containers and decoding and encoding audio and video. It uses FFmpeg and exposes timestamped RGBA video and stereo PCM independently of the device and game mixer.

The writer currently uses FFV1 video and float PCM in Matroska. Readable formats depend on the linked FFmpeg build.

Use `./build.sh test` or `build.bat test` with FFmpeg development libraries and pkg-config available. The tests verify an encode/decode round trip, seeking, and complete resampling from 44.1 kHz to 48 kHz without an audio device or window.
