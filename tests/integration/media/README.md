Five seconds of green, 160x100, and a tone of 440 Hz. `integration.viewer` opens them. Made with
FFmpeg 7.1:

```sh
tone="-f lavfi -i sine=440:r=48000:d=5"
green="-f lavfi -i color=lime:s=160x100:r=5:d=5"
ffmpeg $green $tone -c:v libvpx -b:v 20k -c:a libopus -b:a 16k film.webm
ffmpeg $green $tone -c:v libx264 -crf 40 -pix_fmt yuv420p -c:a aac -b:a 16k -movflags +faststart film.mp4
ffmpeg $tone -c:a libmp3lame -b:a 32k sound.mp3
```
