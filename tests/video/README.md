# Samples of traffic cameras' video

What `tests/video_test.c` reads: a few seconds of two public cameras' HTTP Live Streaming, as their servers sent
them on 24 December 2026, unchanged. One is of each kind of segment the app takes.

| Files | What | From |
|---|---|---|
| `iowa_master.m3u8`, `iowa_media.m3u8` | The stream's two playlists: its one variant, and that variant's last seven segments | `https://video.iowadot.gov/hls/siouxcity/sctv11lb/playlist.m3u8`, and `stream.m3u8` beside it |
| `iowa_init.mp4`, `iowa_segment.mp4` | The init file the playlist's `EXT-X-MAP` names, and segment 2545: fragmented MP4, 480x270, H.264 Main, 33 pictures in 2.2 s, the first a key frame | the same folder |
| `caltrans_master.m3u8`, `caltrans_media.m3u8` | The stream's two playlists | `https://wzmedia.dot.ca.gov/D7/CCTV-196.stream/playlist.m3u8`, and its chunk list |
| `caltrans_segment.ts` | One segment: MPEG-TS, 749 packets, 1280x720, H.264 Main, 150 pictures in 10 s, a key frame every 30 | the same folder |

- **Iowa:** the Iowa Department of Transportation's camera "SC - I-29 @ MM 149.2 (Hamilton Blvd)" in Sioux City.
  Its stream's address is from Iowa DOT's list of traffic cameras, the ArcGIS item "Traffic Cameras"
  (`c4063f200a7b4da5826e2ac86c677cf5`), which is under CC0 1.0.
- **Caltrans:** the California Department of Transportation's CCTV 196 in District 7. Its stream's address is from
  Caltrans's own list of its cameras (`cctvStatusD07.json`), and Caltrans's conditions of use put its site's content
  in the public domain.
