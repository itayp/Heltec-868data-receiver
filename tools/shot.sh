#!/bin/bash
# usage: shot.sh <out.jpg>  grabs a webcam frame (crop around the OLED, 3x upscale)
ffmpeg -loglevel error -f v4l2 -video_size 1280x720 -i /dev/video0 -vf "select=gte(n\,40),crop=360:240:300:330,scale=1080:720:flags=lanczos" -frames:v 1 -y "$1"
