"""app-sdk/ai/examples/: complete sample apps in the cloud generator's format (what lua_example_get returns and
what the capsule agent writes): one flat file per app plus its manifest and simulator script.

    examples/<name>.lua        app.lua: the app's own modules as `local name = (function() ... end)()`, then the UI;
                               kit.lua is NOT included (the bundler / the cloud puts it in front as `kit`)
    examples/<name>.app.json   app.json
    examples/<name>.play.txt   simulator script (app-sdk/ai/SCRIPT.md)
    examples/<name>.md         the one-line request, the clarifying question (if any) and what was decided
    examples/index.json        [{name, title, description, tags, request, asked, question, decision}]

    python app-sdk/tools/ink-apps/examples.py           # rebuild from apps/ink-* and the hand-written ones
    python app-sdk/tools/ink-apps/examples.py --check   # exit 1 when something is stale

The ink-* ones are flattened from apps/<id>/src exactly like the cloud's sync script does (flattenApp);
coin-flip and counter are written by hand in examples/ (only their .md and index entries come from here).
"""
import argparse
import json
import sys
from pathlib import Path

SDK = Path(__file__).resolve().parents[2]
EX = SDK / 'ai/examples'

# name -> (source app or None, title, request, question or None, decision, tags)
EXAMPLES = {
    'coin-flip': (None, '正反面（抛硬币）', '给我设计一个抛硬币的应用',
                  {'q': '墨水屏放不了流畅的 3D 动画。抛硬币想要哪种？',
                   'choices': ['简洁：直接出结果', '有揭晓感：先翻转再出结果', '带统计：记录正反次数', '你看着办']},
                  '用户选「你看着办」：先画硬币立起来的样子 0.4 秒再揭晓（两帧，不做逐帧动画），带正反统计、最近 30 次和连翻 10 次。'
                  '界面叫「正反面」，主按钮「翻一次」。',
                  ['随机', '抛硬币', '决定', '工具', '揭晓', 'random', 'coin', 'custom-drawing', 'dialog', 'history']),
    'counter': (None, '计数器', '做个计数器，数人数用', None,
                '没有需要问的：一页大数字 + 加一 / 减一 + 清零确认，退出保留。最小的完整骨架；'
                '也示范首屏版式：主体（表盘）按剩余空间取大小、上下居中，按钮贴底，计数变了只局部重画表盘。',
                ['工具', '计数', '最小', 'tool', 'counter', 'minimal']),
    'ink-timer': ('ink-timer', '计时器', '做一个番茄钟，也能当倒计时和秒表用', None,
                  '直接做：三个分段（倒计时 / 秒表 / 专注），按结束时间存档，关闭期间结束的下次打开提示；'
                  '倒计时每分钟刷新一次、最后一分钟逐秒；到点振动（haptic 权限）。',
                  ['计时', '倒计时', '番茄钟', '秒表', '专注', 'timer', 'haptic', 'segmented', 'stepper', 'records']),
    'ink-habits': ('ink-habits', '习惯打卡', '帮我做个每天打卡的习惯应用',
                   {'q': '打卡要记录到什么程度？', 'choices': ['只打勾', '打勾 + 连续天数', '再加月历补打', '你看着办']},
                   '用户选「再加月历补打」：今天页勾选、单个习惯的连续天数和月历、新建 / 编辑 / 删除。',
                   ['习惯', '打卡', '日期', '月历', '列表', 'habit', 'calendar', 'list', 'crud']),
    'ink-ledger': ('ink-ledger', '记账本', '我想要一个简单的记账本',
                   {'q': '记账想要多详细？', 'choices': ['只记金额', '金额 + 分类', '分类 + 月度统计', '你看着办']},
                   '用户选「分类 + 月度统计」：月份页（合计、分类条、明细），记一笔（数字键盘、分类、日期），按月分键存档。',
                   ['记账', '金额', '分类', '统计', '月份', 'money', 'keypad', 'chart', 'monthly-storage']),
    'ink-calc': ('ink-calc', '计算器', '做个计算器', None,
                 '直接做：带括号、百分号、乘方、开方的表达式计算器 + 历史页；开方键写成「开方」，更好认。',
                 ['计算', '计算器', '数字', '键盘', 'tool', 'keypad', 'engine-module', 'history']),
    'ink-2048': ('ink-2048', '合成 2048', '做一个 2048 小游戏', None,
                 '直接做：首页（继续 / 新一局 / 棋盘大小 / 最高分 / 规则）→ 棋盘（滑动和按键、撤销一步）→ 成功 / 结束。'
                 '墨水屏不做滑块动画，每步只刷棋盘。',
                 ['游戏', '滑动', '棋盘', '撤销', '最高分', 'game', 'swipe', 'menu', 'undo']),
    'ink-sudoku': ('ink-sudoku', '数独', '我想玩数独', None,
                   '直接做：三档难度，出题用计时器分片（不超预算），数字行、笔记、撤销、提示、冲突标记，进行中的一局分 5 个键存档。',
                   ['游戏', '益智', '数独', '格子', '分片计算', 'game', 'puzzle', 'time-slicing', 'grid']),
    'ink-nim': ('ink-nim', '拿石子', '做一个和电脑对战的小游戏',
                {'q': '想要哪种对战游戏？', 'choices': ['拿石子（简单）', '井字格', '翻牌配对', '你看着办']},
                '用户选「拿石子」：几种排法、先手、电脑应手（穷举）、撤销、结果页。',
                ['游戏', '对战', '电脑', '人机', 'game', 'ai-opponent', 'menu']),
    'ink-pairs': ('ink-pairs', '记忆配对', '做个记忆翻牌游戏给孩子玩', None,
                  '直接做：4×4 / 5×4 / 6×6，点翻两张，看清后自动盖回（下一次点击时），步数、用时、星级记录。'
                  '图案用线条画，不用表情符号（设备字库里没有 emoji）。',
                  ['游戏', '记忆', '翻牌', '孩子', '图案', 'game', 'kids', 'custom-drawing', 'grid']),
}


def norm(text):
    return text.replace('\r\n', '\n')


def flatten(src_app):
    """Same text as the cloud's flattenApp (scripts/sync-luaapp.mjs)."""
    app = SDK / 'apps' / src_app
    spec = json.loads((app / 'src/bundle.json').read_text(encoding='utf-8'))
    parts = []
    for name, rel in spec['modules']:
        if name == 'kit':
            continue
        body = norm((app / 'src' / rel).resolve().read_text(encoding='utf-8')).rstrip('\n')
        parts.append(f'-- ==== 模块 {name} ====\nlocal {name} = (function()\n{body}\nend)()\n')
    parts.append('-- ==== 界面（K = kit）====\n' + norm((app / 'src' / spec['main']).read_text(encoding='utf-8')))
    return '\n'.join(parts)


def request_md(meta):
    _, title, request, question, decision, tags = meta
    lines = [f'# {title}', '', f'**一句话需求**：{request}', '']
    if question:
        lines += ['**反问**（ask，显示在设备的「BoBo 胶囊请求您的回答」里）：', '', f"> {question['q']}", '>',
                  '> ' + ' · '.join(f'{i + 1} {c}' for i, c in enumerate(question['choices'])), '']
    else:
        lines += ['**反问**：没有（按默认规格直接做）。', '']
    lines += [f'**决定**：{decision}', '', f"标签：{', '.join(tags)}", '']
    return '\n'.join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true')
    a = ap.parse_args()
    want = {}
    index = []
    for name, meta in EXAMPLES.items():
        src_app = meta[0]
        if src_app:
            app = SDK / 'apps' / src_app
            want[f'{name}.lua'] = flatten(src_app)
            want[f'{name}.app.json'] = norm((app / 'app.json').read_text(encoding='utf-8'))
            want[f'{name}.play.txt'] = norm((app / 'sim/play.txt').read_text(encoding='utf-8'))
        want[f'{name}.md'] = request_md(meta)
        manifest_text = want.get(f'{name}.app.json') or norm((EX / f'{name}.app.json').read_text(encoding='utf-8'))
        manifest = json.loads(manifest_text)
        index.append({'name': name, 'title': meta[1], 'description': manifest.get('description', ''), 'tags': meta[5],
                      'request': meta[2], 'asked': bool(meta[3]), 'question': meta[3], 'decision': meta[4]})
    want['index.json'] = json.dumps(index, ensure_ascii=False, indent=1) + '\n'
    stale = 0
    for fname, text in want.items():
        p = EX / fname
        old = norm(p.read_text(encoding='utf-8')) if p.exists() else None
        if old != text:
            if a.check:
                print(f'stale: ai/examples/{fname}')
                stale += 1
            else:
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(text, encoding='utf-8', newline='\n')
    keep = set(want) | {f'{n}{s}' for n in EXAMPLES for s in ('.lua', '.app.json', '.play.txt')}
    for p in sorted(EX.iterdir()) if EX.exists() else []:
        if p.name not in keep:
            print(f'{"stray" if a.check else "unexpected"}: ai/examples/{p.name}')
            stale += a.check
    if a.check:
        sys.exit(1 if stale else 0)
    print(f'-> ai/examples: {len(EXAMPLES)} examples')


if __name__ == '__main__':
    main()
