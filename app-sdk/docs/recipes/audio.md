# 播放音频（API 4）

正式例子：`../../apps/music`（FLAC/MP3 播放器）。完整语义：`../../include/bobo_app.h` 的 audio 一节。

```c
if (!(bobo_capabilities() & BOBO_CAP_AUDIO)) { /* 这块板子没有扬声器：提示 */ }
draw_player();                                   /* 先画界面：第一次 open 约 0.8 秒 */
if (bobo_audio_open(44100, 2) != BOBO_AUDIO_OK) { /* 提示 */ }
bobo_keep_awake(true);                           /* 播放时不自动休眠 */
for (;;) {
  bobo_event_t ev;
  if (bobo_wait_event(&ev, 20)) {
    if (ev.type == BOBO_EV_EXIT) break;          /* 保存播放位置后返回 */
    if (ev.type == BOBO_EV_AUDIO && ev.button == BOBO_AUDIO_EV_AVAILABLE) bobo_audio_pause(false);
  }
  while (bobo_audio_space() >= FRAMES) {         /* 把缓冲填满再去做别的 */
    size_t n = decode(pcm, FRAMES);              /* 交错 int16 */
    if (!n) break;
    bobo_audio_write(pcm, n);
  }
}
```

- 任意采样率 8–192 kHz、1–8 声道；宿主混成单声道、重采样，缓冲约 6 秒：刷新墨水屏、读卡时不断音，
  只要在这些操作之间把缓冲填满。一次阻塞别超过约 4 秒。
- 位置 = 开始写的位置 + `bobo_audio_played()`（`flush` 后从 0 算）。跳转/换歌用 `bobo_audio_flush()`。
- 语音助手要用扬声器时收到 `BOBO_EV_AUDIO`（`BOBO_AUDIO_EV_INTERRUPTED`），用完后 `AVAILABLE`。
- 只在前台：应用退出时宿主关音频、恢复音量；`bobo_keep_awake` 也自动取消。
- 解码器：`dr_flac`、`minimp3`（`src/third_party/`）。API 6 起 64 位除法不再需要绕开（`dr_wav` 也能用）。
