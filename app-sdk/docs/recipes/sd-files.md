# 读 TF 卡上的文件（API 4）

```c
int dir = bobo_sd_dir_open("/Music");
bobo_sd_entry_t e;
while (dir > 0 && bobo_sd_dir_next(dir, &e)) bobo_log("%s %s %ld", e.is_dir ? "d" : "-", e.name, (long)e.size);
bobo_sd_dir_close(dir);

int f = bobo_sd_open("/Music/a.flac");
static uint8_t buf[4096];
int n = bobo_sd_read(f, buf, sizeof(buf));   /* 0 = 结尾，-1 = 出错 */
bobo_sd_seek(f, 1024);                         /* 从文件开头算 */
bobo_sd_close(f);
```

- `app.json` 写 `"api": 4`（或更高）；运行时可查 `bobo_capabilities() & BOBO_CAP_SD_READ`。
- 只读。路径是绝对 UTF-8 路径，≤ 255 字节，不能有 `.`、`..` 段和反斜杠；系统数据文件夹读不到、
  根目录列表里也看不到。
- 同时最多 8 个文件、4 个目录；应用退出时宿主全部关掉。列目录是卡上的顺序（不排序）。
- 大目录扫描放在帧外，扫描中定期 `bobo_wait_event(&ev, 0)`。
- 写文件只能写自己的应用目录（`bobo_file_write`，见 `data-files.md`）。
- 调试时看卡上有什么：`bobo ls apps/<id>` 只看得到应用目录和 `dev/`；其他位置用设备的「文件传输」。
