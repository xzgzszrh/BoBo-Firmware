# 随应用分发数据文件（files/）和保存用户数据（user/）

## 只读数据：files/

应用源码目录下的 `files/` 原样复制进安装目录：`files/books/cet4.bin` → 设备上应用目录的
`books/cet4.bin`。子目录也在这里预先建好。

```c
static uint8_t* load(const char* name, int max) {
  uint8_t* buf = malloc(max);                       /* PSRAM，几 MB 没问题 */
  int n = buf ? bobo_file_read(name, buf, max) : -1;  /* 只能从开头整体读 */
  if (n < 0) { free(buf); return NULL; }
  return buf;
}
```

- 用 `tools/` 里的脚本从原始数据生成（脚本进 git；> 1 MB 的生成文件不进 git，README 写清下载地址和校验和）。
- 文件名只允许 `[A-Za-z0-9._-/]`，≤ 96 字符，不能有 `..`；`app.json`、`mcp.json`、`app.elf`、`state.json`
  不能用文件接口读写。
- `bobo push` 会上传 `files/` 的全部内容；商店包是否带 `files/` 以 `pack.py` 为准。

## 用户数据：user/

- `bobo_file_write("user/progress.bin", ...)` 自动建文件夹；`user/` 和 `state.json` 在更新、重装
  （推送、侧载、商店）后都保留。安装包里不要带 `user/`。
- `bobo_file_write` 截断后整体重写：重要数据先写临时名，读回校验，再 `bobo_file_rename`（API 5）。
- 小设置用 `bobo_state_set`（几 KB 以内，每次重写整个文件）。

## 调试

```
bobo ls apps/<id>/user                 # 看设备上的文件（开发者模式）
bobo get apps/<id>/user/progress.bin -o progress.bin
bobo rm apps/<id>/user -r              # 清空用户数据重测
```
