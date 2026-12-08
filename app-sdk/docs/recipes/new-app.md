# 新建应用：选类型

| 需求 | 类型 | 文件 | 菜谱 |
|---|---|---|---|
| 查询、浏览、领券这类「调接口 + 列表/详情/表单」 | 清单应用 | app.json + mcp.json + ui.json | `ui-json-app.md`、`cloud-tools.md` |
| 只给 AI 助手用的工具（不需要界面） | 清单应用 | app.json + mcp.json | `cloud-tools.md` |
| 自己画界面：动画、画图、本地硬件、离线数据、音频 | ELF 应用 | app.json + src/*.c | `elf-app.md` |
| ELF 界面 + AI 也能调的工具 | 两者兼有 | 以上都有 | 两个都看 |

原则：能用 `mcp.json` + `ui.json` 做的不写 C；ELF 只在用户打开时加载，退出即卸载。

## 步骤

```
bobo new <id>          # ELF 模板：app.json + src/main.c + icon.png
bobo new <id> --ui     # ui.json 模板：app.json + ui.json + icon.png（只用 bobo.* 内置工具，导入即可运行）
```

规则（包结构、字段、版本、界面、审核）：`../spec.md`。

1. 起 id：`[a-z0-9][a-z0-9-]{1,38}[a-z0-9]`，就是商店 slug 和设备上的文件夹名，不能改。
2. 填 `app.json`：`name`（中文）、`name_en`、`version`、`api`、`description`（字段见
   `reference/app-json.md`）。`api` 写代码实际需要的最低级（模板是 1），用到更高级的函数时构建会告诉你改成几。
3. 画 `icon.png`：正方形、黑色线条、白底，构建时转成 40/56 px 1-bit。
4. 写 `README.md`（功能、数据来源与许可、测试步骤、已知限制）和 `NEEDS.md`（缺的平台能力）。
5. `bobo push <app> --run`（USB）或 `bobo pack` + `bobo import`（本地导入，`local-import.md`），在两种设备上截图检查。

清单应用也能 `push`：没有 `src/` 时直接上传 app.json / mcp.json / ui.json（`bobo push` 会先构建出
`dist/<target>/<id>/`，图标同样会转换）。工具在 BoBo 云端执行，要在 BoBo 网站「应用与连接」里添加。
