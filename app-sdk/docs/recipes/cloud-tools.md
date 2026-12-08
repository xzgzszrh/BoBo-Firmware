# 云端工具（mcp.json）

格式：`../../../docs/apps-platform.md`「mcp.json」；要点：`../../GUIDE.md` 第 8 节；例子：`../../examples/mcd/`、`../../examples/weather/`。

注意：带 `mcp.json` 的应用，云端只提供**审核通过的版本**里的工具（`../spec.md` §1）；本地导入的版本要等这个版本审核通过。

- 工具在 **BoBo 云端** 执行（不是设备上）：用户在 BoBo 网站「应用与连接」里添加应用、填设置或授权；
  AI 语音助手、`ui.json` 界面、ELF 的 `bobo_cloud_call_*`（API 3）用的是同一套工具。
- 名字对模型显示为 `<prefix>_<name>`；描述写中文，说清何时用、参数含义和单位、返回什么；参数少而明确。
- 模板：`{{args.x}}`、`{{state.x}}`、`{{device.id}}`，可加 `|url`、`|json`。只能请求 `https://`，
  20 秒超时，回复最多 48 KB；用 `select` / `max_chars` 裁剪。
- 需要登录：`app.json` 写 `"auth": {"type": "oauth", "provider": "..."}`，令牌是 `{{state.access_token}}`。
- 凭据（`secret: true` 的设置、名字含 token/key/password 的键）不会展开进描述，也不要写进日志。

## ELF 里调用自己的工具（API 3）

```c
int h = bobo_cloud_call_start("query-meals", "{\"city\":\"beijing\"}", NULL);
for (;;) {
  bobo_event_t ev;
  if (bobo_wait_event(&ev, 150) && ev.type == BOBO_EV_EXIT) { bobo_cloud_call_cancel(h); return 0; }
  size_t len = 0;
  int r = bobo_cloud_call_poll(h, buf, sizeof(buf), &len);   /* buf: malloc 的大缓冲 */
  if (r == BOBO_CLOUD_PENDING) continue;
  if (r == BOBO_CLOUD_ERR_BUFFER) { /* 换 len+1 大小的缓冲再 poll */ }
  break;  /* DONE: buf 是结果；NOT_SET_UP / AUTH: 提示去网站「应用与连接」 */
}
```

## 验证

1. 网站上「测试」每个工具。
2. 设备串口：`CMD:APPS:CLOUD`（连接状态）、`CMD:APPS:CALLRAW:<prefix>_<tool> {...}`（看真实返回）。
   用 `bobo cmd "APPS:CALLRAW:mcd_query-my-account {}" --wait 10` 发送。
3. 语音实际问一次。
