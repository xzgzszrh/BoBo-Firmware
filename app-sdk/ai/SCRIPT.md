# 试运行脚本格式（luasim）

`sim.run({script})`、`node cli.mjs run APP SCRIPT OUT`、本地 `luasim.py` 共用。一行一个命令，`#` 开头是注释，空行忽略。坐标是竖屏逻辑像素（3.97 寸 480×800，4.7 寸 684×1216）；**优先用 `tap_id`**，同一份脚本两种屏幕都能用。

应用在第一行命令之前已经 `start()`；脚本结束后会 `stop()`。

| 命令 | 含义 |
|---|---|
| `tap X Y` | 点按 |
| `long_tap X Y` | 长按（≥ 0.5 s） |
| `tap_id ID [INDEX]` | 点应用登记的区域 ID（第 INDEX 个；不写 = 最后登记的那个）。kit 控件的 id 就是 `K.button{id=}` / `K.row{id=}` 等写的 id；标题栏返回箭头是 `kb`，标题栏右侧按钮是 `kt 1`、`kt 2`…，对话框按钮是 `dlg 1`、`dlg 2`…，步进器是 `dec` / `inc`。找不到区域记为 `scriptErrors` |
| `long_tap_id ID [INDEX]` | 长按某个区域 |
| `key up\|down\|confirm [short\|long\|double]` | 省略手势即 short。上 / 下普通事件保留；确认或双击仅在本板已借到相应手势时送达，未借到记 note，不伪造事件。s3/plus 的确认仅短按；sf57 仅作布局 / 无借键回落测试。脚本先点通全部操作，再测按键；用状态或日志验证，不要只看脚本是否报错 |
| `swipe left\|right\|up\|down [X Y]` | 从 X Y（默认屏幕中心）滑出三分之一屏。从最左 5% 起手的右滑是系统返回：应用 stop 并结束 |
| `drag X1 Y1 X2 Y2` | 从一点拖到另一点（方向取位移大的一轴） |
| `wait MS` | 时钟前进 MS 毫秒，到期的计时器依次触发（最长 7 天） |
| `cover` / `uncover` | 被控制中心盖住（suspend）/ 回到前台（resume + redraw） |
| `restart` | stop() 后重新 start()，存档保留：用来检验"退出后回到原处" |
| `text VALUE` / `text_cancel` | 回答应用打开的系统键盘（`K.ask` / `bobo.input.text`） |
| `put NAME TEXT` | 往应用的数据文件夹写文件（例如写一个损坏的 kv.txt 测试读档容错） |
| `shot NAME` | 记录当前屏幕为 NAME（shots="named" 时出 PNG） |

写 `tap_id` 时注意（上一次真模型评测里点不到的步骤几乎都是这几种）：
- 同一份脚本跑两块屏。3.97 寸能放的列表行比 4.7 寸少，`K.list` 放不下会分页，后面的行在第 2 页：固定的少量选项要一屏放下；会增长的列表先 `swipe up` 翻页再点。
- `dlg N` 只在对话框开着时存在：只点一定会弹出的对话框；计时到点才弹的先 `wait` 够；随机的结局（猜中、赢了）不要写进脚本。
- `kt N` 来自当前页的 `tools`；进了别的页再点要先确认那一页也有。
- 一步没点到，后面的步骤多半都在错的页面上：先修第一处。

环境是固定的，结果可复现：开机时钟 2026-11-21 08:00 UTC、时区 +8；随机种子默认 0x5EED2026（`seed` 参数可改）；和出厂设备一样装有 SD 系统字库，中文都能显示。

## 例子（计时器）

```
# 主页 → 选 3 分钟 → 开始 → 等到结束 → 关掉对话框 → 记录页 → 返回 → 重启恢复
shot home
tap_id preset 2
tap_id start
wait 60000
shot running
wait 130000
shot done
tap_id dlg 1
tap_id kt 1
shot records
tap_id kb
restart
shot resumed
key down
key down long
```

## 结果

每一步：`{i, cmd, running, exited, changed, commits:[{mode, rects}], logs, notes, instr, error, shot}`；
汇总 `summary`：`{ok, steps, commits, half, errors, scriptErrors, stats:{callbacks, maxInstructions, heapPeak, heapLimit, sourceBytes}, peaks:{timers, regions}, layout:{fit, off, overlap}}`。
`ok` = 没有运行错误、脚本也都执行到了。
