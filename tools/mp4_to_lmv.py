#!/usr/bin/env python3
"""Disaridaki H.264/HEVC .mp4 videolarini LumanovOS uyumlu MJPEG+PCM .mp4'e cevirir.

Kullanim: python3 tools/mp4_to_lmv.py girdi.mp4 cikti.mp4 [genislik=384] [fps=20]
(Host makinede ffmpeg kurulu olmalidir.)
"""
import subprocess
import sys


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    w = int(sys.argv[3]) if len(sys.argv) > 3 else 384
    fps = int(sys.argv[4]) if len(sys.argv) > 4 else 20
    cmd = [
        "ffmpeg", "-y", "-i", src,
        "-vf", f"scale={w}:-2,fps={fps},format=yuvj420p",
        "-c:v", "mjpeg", "-q:v", "5",
        "-c:a", "pcm_s16le", "-ar", "22050", "-ac", "2",
        dst,
    ]
    subprocess.check_call(cmd)
    print(f"Hazir: {dst} ({w}px @ {fps} FPS MJPEG + 22050 Hz PCM)")


if __name__ == "__main__":
    main()
