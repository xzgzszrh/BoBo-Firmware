#!/usr/bin/env python3
"""bobo-hal os/mem/log codemod: move BoBo's own firmware code (src/, lib/) from FreeRTOS, heap_caps and
<Logging.h> onto bobo-hal (<bobo/os.h>, <bobo/mem.h>, <bobo/log.h>).

The mechanical part of the migration is this script, not hand edits, so
it can be re-run after other branches merge (drop the output commit, merge, run again).

  python -I hal_codemod.py <checkout> [--dry-run] [--report FILE] [--only os,mem,log]

Properties
- Only recognised, unambiguous patterns are rewritten; everything else is left alone and listed in the
  report ("remaining native identifiers / notes") with the reason.
- Comments, string and character literals are never touched (patterns are matched on a same-length
  masked copy of the source); the file's line endings (CRLF in Windows checkouts) are preserved.
- Idempotent: a second run over its own output changes nothing.
- Every replacement is a call to an always-inline bobo-hal forwarder with the same arguments, so the
  generated code is the same as before (probe/compare_pairs.py; tools/symdiff.py on the whole ELF).

What is rewritten (HANDLERS table):
  os   xTaskCreate / xTaskCreatePinnedToCore -> bobo::os::spawn({name, stack, prio, core}, fn, arg[, &h]);
       vTaskDelete, vTaskDelay, taskYIELD, task notifications, current task, stack high-water mark;
       mutexes / recursive mutexes / binary semaphores (kind decided from where the handle is created;
       a plain take/give on a recursive mutex is left native); queues; TaskHandle_t / SemaphoreHandle_t /
       QueueHandle_t / TickType_t declarations; timeouts (portMAX_DELAY -> kForever, pdMS_TO_TICKS(x) ->
       ms(x), 0 -> kNoWait).
  mem  heap_caps_{malloc,calloc,realloc,aligned_alloc,*_prefer,free} calls and heap statistics ->
       bobo::mem::*, MALLOC_CAP_* -> bobo::mem::{Internal,Psram,Dma,Exec,Byte,Word,Default}. The ADDRESS of
       heap_caps_free (deleters, mbedTLS hooks) is left alone: taking the address of an always-inline
       wrapper would create an extra out-of-line copy. Flags stored into ESP-IDF component config structs
       stay MALLOC_CAP_*.
  log  a .cpp that includes <Logging.h> only to log switches to <bobo/log.h> (no Arduino.h), when the file
       itself uses nothing Arduino.h provided; the standard headers it relied on through Arduino.h /
       Logging.h are added explicitly.
"""
import argparse
import os
import re

# ----------------------------------------------------------------------------------------------- scope
EXTS = ('.cpp', '.h', '.hpp')  # .c files cannot use C++ namespaces; none of ours need the change
EXCLUDE_DIRS = {
    'lib/bobo-hal': 'the HAL itself',
    'lib/Logging': 'ESP32 log backend (logPrintf, Arduino serial shim)',
    'lib/expat': 'vendored third-party', 'lib/miniz': 'vendored third-party', 'lib/opus': 'vendored third-party',
    'lib/uzlib': 'vendored third-party', 'lib/elf_loader': 'vendored third-party (Espressif elf_loader)',
    'lib/UsbHostIdf': 'deferred: ESP-IDF USB host stack (ESP-DEPENDENCIES section 2)',
    'lib/Cellular': 'deferred: 4G module', 'src/camera': 'deferred: UVC camera / USB host',
}
EXCLUDE_FILES = {
    'src/network/Cellular.cpp': 'deferred: 4G module',
    'src/ai/PsramTask.cpp': 'PSRAM-stack task helper; becomes bobo::os spawn(stackInPsram) inside the ESP32 backend',
    'src/ai/PsramTask.h': 'PSRAM-stack task helper (see PsramTask.cpp)',
    'src/platform/UsbSerialJtagHandoff.cpp': 'ESP32 USB-Serial-JTAG interrupt code (HAL-PERF rule 2: ISR side untouched)',
}

# Handles whose kind cannot be read off a creation site in the same file pair (guards over a handle passed
# in, a callback's context pointer, an accessor function). M = mutex, R = recursive mutex, S = semaphore.
SEM_OVERRIDES = {
    'src/activities/reader/ComicPageCache.cpp': {'mutex': 'M', 'm': 'M'},  # Locked(mutex_) guard
    'src/audio/BluetoothAudio.cpp': {'s_': 'M', 's': 'M'},  # Guard only wraps lock_/opLock_/txLock_ (mutexes)
    'src/ai/VoiceAssistant.cpp': {'lock_': 'M', 'lock': 'M'},  # Guard(QueueDefinition*) over lock_ (mutex)
    'src/mcp/McpService.cpp': {'lock_': 'M', 'lock': 'M'},  # Guard(QueueDefinition*) over lock_ (mutex)
    'src/NetworkStartup.cpp': {'s': 'S', 'done': 'S'},  # tcpip_callback context = the binary semaphore `done`
    'src/poster/PosterStore.cpp': {'lockHandle': 'R', 'handle': 'R'},  # lockHandle() returns the recursive mutex
}
# Raw FreeRTOS spellings of a handle type, per file.
TYPE_OVERRIDES = {
    'src/ai/VoiceAssistant.cpp': [(r'\bQueueDefinition\s*\*\s*', 'bobo::os::MutexHandle ')],
    'src/mcp/McpService.cpp': [(r'\bQueueDefinition\s*\*\s*', 'bobo::os::MutexHandle ')],
}

KIND_TYPE = {'M': 'bobo::os::MutexHandle', 'R': 'bobo::os::RecursiveMutexHandle', 'S': 'bobo::os::SemaphoreHandle'}

CAPS = {
    'MALLOC_CAP_INTERNAL': 'bobo::mem::Internal', 'MALLOC_CAP_SPIRAM': 'bobo::mem::Psram',
    'MALLOC_CAP_DMA': 'bobo::mem::Dma', 'MALLOC_CAP_EXEC': 'bobo::mem::Exec', 'MALLOC_CAP_8BIT': 'bobo::mem::Byte',
    'MALLOC_CAP_32BIT': 'bobo::mem::Word', 'MALLOC_CAP_DEFAULT': 'bobo::mem::Default',
}

FREERTOS_ID = re.compile(
    r'\b(?:(?:x|v|ux|ul|pc|pv|e)(?:Task|Queue|Semaphore|EventGroup|Timer|StreamBuffer|MessageBuffer|Port)[A-Z]\w*'
    r'|pd[A-Z_]+|port[A-Z_]\w*|config[A-Z_]\w*|tsk[A-Z_]\w*|task[A-Z]{2,}\w*'
    r'|TaskHandle_t|QueueHandle_t|SemaphoreHandle_t|EventGroupHandle_t|TimerHandle_t|TickType_t|BaseType_t'
    r'|UBaseType_t|StaticTask_t|StackType_t|StreamBufferHandle_t|StaticStreamBuffer_t|TaskFunction_t|TaskStatus_t'
    r'|eTaskState|eNotifyAction|QueueDefinition|eSuspended|eIncrement|eSetBits|eNoAction|eRunning|eBlocked)\b')
HEAP_ID = re.compile(r'\b(?:heap_caps_\w+|MALLOC_CAP_\w+|multi_heap_\w+)\b')
FREERTOS_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]freertos/(?:FreeRTOS|task|semphr|queue)\.h[>"][^\n]*\n?', re.M)
HEAP_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]esp_heap_caps\.h[>"][^\n]*\n?', re.M)
LOGGING_INCLUDE = re.compile(r'^([ \t]*#[ \t]*include[ \t]*)[<"]Logging\.h[>"]', re.M)


# ------------------------------------------------------------------------------------------- lexing
def mask(text):
    """Same-length copy of `text` with comments and the contents of string/char literals blanked."""
    out = list(text)
    n = len(text)

    def blank(a, b):
        for k in range(a, b):
            if out[k] != '\n':
                out[k] = ' '

    i = 0
    while i < n:
        c = text[i]
        if c == '/' and text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
        elif c == '/' and text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            blank(i, j)
            i = j
        elif c == '"':
            if i > 0 and text[i - 1] == 'R':
                m = re.match(r'"([^()\\\s]{0,16})\(', text[i:])
                if m:
                    end = text.find(')' + m.group(1) + '"', i + m.end())
                    end = n if end < 0 else end + len(m.group(1)) + 2
                    blank(i + 1, end - 1)
                    i = end
                    continue
            j = i + 1
            while j < n and text[j] != '"' and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            blank(i + 1, min(j, n))
            i = min(j + 1, n)
        elif c == "'":
            if i > 0 and text[i - 1].isalnum() and i + 1 < n and text[i + 1].isalnum():
                s = i - 1
                while s >= 0 and (text[s].isalnum() or text[s] in "_'."):
                    s -= 1
                if text[s + 1].isdigit():  # digit separator: 12'288
                    i += 1
                    continue
            j = i + 1
            while j < n and text[j] != "'" and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            blank(i + 1, min(j, n))
            i = min(j + 1, n)
        else:
            i += 1
    return ''.join(out)


def match_paren(code, i):
    depth = 0
    for j in range(i, len(code)):
        ch = code[j]
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
            if depth == 0:
                return j
    return -1


def split_args(code, a, b):
    spans, depth, s = [], 0, a
    for j in range(a, b):
        ch = code[j]
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            depth -= 1
        elif ch == ',' and depth == 0:
            spans.append((s, j))
            s = j + 1
    spans.append((s, b))
    if len(spans) == 1 and not code[a:b].strip():
        return []
    return spans


def expr_end(code, i):
    """End of the expression starting at i: first `;` or `,` / closing bracket at depth 0."""
    depth = 0
    for j in range(i, len(code)):
        ch = code[j]
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            if depth == 0:
                return j
            depth -= 1
        elif ch in ';,' and depth == 0:
            return j
    return len(code)


COMMENT_RE = re.compile(r'//[^\n]*|/\*.*?\*/', re.S)


class Arg:
    def __init__(self, text, code):
        self.text, self.code = text, code
        self.new = None  # transformed text of the argument (without the comments around it)
        lead = len(code) - len(code.lstrip())
        tail = len(code.rstrip())
        self.lead_comments = COMMENT_RE.findall(text[:lead])
        self.tail_comments = COMMENT_RE.findall(text[tail:])
        self.core_code = code[lead:tail]

    @property
    def s(self):
        return self.core_code.strip()


def last_ident(expr_code):
    """Key used to classify a handle expression: its last identifier (`g.lock` -> lock, `f()` -> f)."""
    e = expr_code.strip()
    while e.endswith('()'):
        e = e[:-2].rstrip()
    m = re.search(r'(\w+)\s*\)*\s*$', e)
    return m.group(1) if m else None


# ------------------------------------------------------------------------------------------ the pass
class FileCtx:
    def __init__(self, rel, kinds, full_code):
        self.rel = rel
        self.kinds = kinds  # handle key -> 'M' | 'R' | 'S'
        self.full_code = full_code
        self.changes = 0
        self.notes = []
        self.core_idents = set()
        self.prio_idents = set()
        self.modules = set()

    def note(self, msg):
        self.notes.append(msg)


def timeout(arg_new):
    """Native timeout expression -> bobo::os ticks expression (same value)."""
    t = arg_new.strip()
    if t in ('0', '0U', '0u'):
        return 'bobo::os::kNoWait'
    t = re.sub(r'\bportMAX_DELAY\b', 'bobo::os::kForever', t)
    t = re.sub(r'\bpdMS_TO_TICKS\s*\(', 'bobo::os::ms(', t)
    t = re.sub(r'(\?\s*)0(\s*:)', r'\1bobo::os::kNoWait\2', t)
    t = re.sub(r'(:\s*)0\s*$', r'\1bobo::os::kNoWait', t)
    return t


def caps(arg_new):
    """MALLOC_CAP_* -> bobo::mem flags; None if an unknown MALLOC_CAP_ flag is used."""
    t = re.sub(r'\bMALLOC_CAP_\w+\b', lambda m: CAPS.get(m.group(0), m.group(0)), arg_new.strip())
    return None if re.search(r'\bMALLOC_CAP_\w+', t) else t


def comparison(code, close):
    """`== pdPASS` etc. right after a call: (polarity, length). polarity +1 keep, -1 negate, 0 none."""
    m = re.match(r'\s*(==|!=)\s*(pdPASS|pdTRUE|pdFALSE|pdFAIL)\b', code[close + 1:])
    if not m:
        return 0, 0
    positive = m.group(2) in ('pdPASS', 'pdTRUE')
    eq = m.group(1) == '=='
    return (1 if positive == eq else -1), m.end()


def is_null(s):
    return s in ('nullptr', 'NULL', '0')


def retype_sem(arg_new, kind):
    return re.sub(r'\bSemaphoreHandle_t\b', KIND_TYPE[kind], arg_new)


def core_constant(ctx, ident):
    """Initializers of `constexpr BaseType_t <ident> = ...;` mapped to bobo::os::Core, or None."""
    inits = re.findall(r'\bconstexpr\s+BaseType_t\s+' + ident + r'\s*=\s*([^;]+);', ctx.full_code)
    if not inits:
        return None
    names = {'0': 'bobo::os::Core::Background', '1': 'bobo::os::Core::App', 'tskNO_AFFINITY': 'bobo::os::Core::Any'}
    out = []
    for init in inits:
        s = init.strip()
        if s in names:
            out.append(names[s])
            continue
        m = re.fullmatch(r'(.*\?)\s*(0|1)\s*:\s*(0|1)', s, re.S)
        if not m:
            return None
        out.append(m.group(1).rstrip() + ' ' + names[m.group(2)] + ' : ' + names[m.group(3)])
    return out


def h_spawn(ctx, name, args, call_start, text, code):
    pinned = name == 'xTaskCreatePinnedToCore'
    if len(args) != (7 if pinned else 6):
        return None
    fn, tname, stack, arg, prio, handle = args[:6]
    core = args[6] if pinned else None
    cs = core.s if core else 'tskNO_AFFINITY'
    core_new = {'0': 'bobo::os::Core::Background', '1': 'bobo::os::Core::App',
                'tskNO_AFFINITY': 'bobo::os::Core::Any'}.get(cs)
    if core_new is None:
        if not re.fullmatch(r'[A-Za-z_]\w*', cs) or core_constant(ctx, cs) is None:
            ctx.note(f'{name}: core argument {cs!r} is not a 0/1 constant, left native')
            return None
        ctx.core_idents.add(cs)
        core_new = cs
    if re.fullmatch(r'[A-Za-z_]\w*', prio.s):
        ctx.prio_idents.add(prio.s)
    elems = [(tname, tname.new.strip()), (stack, stack.new.strip()), (prio, prio.new.strip()), (core, core_new)]
    rest = [(fn, fn.new.strip()), (arg, arg.new.strip())]
    if not is_null(handle.s):
        rest.append((handle, handle.new.strip()))
    ctx.modules.add('os')
    if not any(a.lead_comments or a.tail_comments for a in args):
        return 'bobo::os::spawn({' + ', '.join(t for _, t in elems) + '}, ' + ', '.join(t for _, t in rest) + ')'
    # Keep each argument's comment: one argument per line, its comment after it. The comment written after
    # an argument's comma is lexically at the start of the next argument.
    following = {id(args[i]): args[i + 1] for i in range(len(args) - 1)}

    def comment_of(a):
        if a is None:
            return []
        b = following.get(id(a))
        return list(a.tail_comments) + (list(b.lead_comments) if b is not None else [])
    line_start = text.rfind('\n', 0, call_start) + 1
    base = len(text[line_start:call_start]) - len(text[line_start:call_start].lstrip())
    indent = ' ' * (base + 4)
    lines = ['bobo::os::spawn(']
    for i, (a, t) in enumerate(elems):
        cm = comment_of(a)
        lines.append(indent + ('{' if i == 0 else '') + t + ('},' if i == len(elems) - 1 else ',')
                     + ('  ' + ' '.join(cm) if cm else ''))
    for i, (a, t) in enumerate(rest):
        cm = comment_of(a)
        lines.append(indent + t + ('' if i == len(rest) - 1 else ',') + ('  ' + ' '.join(cm) if cm else ''))
    return '\n'.join(lines) + '\n' + ' ' * base + ')'


def simple(target, n_args, module, arg_fn=None):
    def h(ctx, name, args, *_):
        if len(args) != n_args:
            return None
        parts = [a.new.strip() for a in args]
        if arg_fn:
            parts = arg_fn(ctx, args, parts)
        ctx.modules.add(module)
        return target + '(' + ', '.join(parts) + ')'
    return h


def h_task_delete(ctx, name, args, *_):
    if len(args) != 1:
        return None
    ctx.modules.add('os')
    return 'bobo::os::task_exit()' if is_null(args[0].s) else 'bobo::os::task_delete(' + args[0].new.strip() + ')'


def h_delay(ctx, name, args, *_):
    if len(args) != 1:
        return None
    a = args[0]
    ctx.modules.add('os')
    c = a.core_code
    if re.match(r'pdMS_TO_TICKS\s*\(', c) and match_paren(c, c.index('(')) == len(c) - 1:
        inner = a.new.strip()
        return 'bobo::os::sleep_ms(' + inner[inner.index('(') + 1:-1].strip() + ')'
    return 'bobo::os::sleep_ticks(' + a.new.strip() + ')'


def h_notify(ctx, name, args, *_):
    if len(args) != 3 or args[1].s != '1' or args[2].s != 'eIncrement':
        ctx.note(f'xTaskNotify with value/action other than (1, eIncrement), left native')
        return None
    ctx.modules.add('os')
    return 'bobo::os::notify_increment(' + args[0].new.strip() + ')'


def h_notify_take(ctx, name, args, *_):
    if len(args) != 2:
        return None
    clear = {'pdTRUE': 'true', 'pdFALSE': 'false'}.get(args[0].s, args[0].new.strip())
    ctx.modules.add('os')
    return 'bobo::os::notify_take(' + clear + ', ' + timeout(args[1].new) + ')'


def h_task_name(ctx, name, args, *_):
    if len(args) != 1 or not is_null(args[0].s):
        return None
    ctx.modules.add('os')
    return 'bobo::os::current_task_name()'


def sem_call(op):
    def h(ctx, name, args, *_):
        if op in ('create_mutex', 'create_rmutex', 'create_binary'):
            if args:
                return None
            ctx.modules.add('os')
            return {'create_mutex': 'bobo::os::mutex_create()', 'create_rmutex': 'bobo::os::rmutex_create()',
                    'create_binary': 'bobo::os::sem_create_binary()'}[op]
        if not args:
            return None
        h0 = args[0]
        key = last_ident(h0.core_code)
        if op in ('take_r', 'give_r'):
            kind = 'R'
        elif op == 'give_isr':
            kind = 'S'
        else:
            kind = ctx.kinds.get(key)
            if kind is None:
                ctx.note(f'{name}({h0.s}): handle kind unknown, left native')
                return None
            if kind == 'R' and op in ('take', 'give'):
                ctx.note(f'{name}({h0.s}): plain take/give on a recursive mutex, left native')
                return None
        hnew = retype_sem(h0.new.strip(), kind)
        if op in ('take', 'take_r'):
            if len(args) != 2:
                return None
            t = timeout(args[1].new)
            fn = {'M': 'mutex_lock', 'R': 'rmutex_lock', 'S': 'sem_take'}[kind]
            out = f'bobo::os::{fn}({hnew})' if kind in 'MR' and t == 'bobo::os::kForever' else \
                f'bobo::os::{fn}({hnew}, {t})'
        elif op in ('give', 'give_r'):
            if len(args) != 1:
                return None
            out = f'bobo::os::{ {"M": "mutex_unlock", "R": "rmutex_unlock", "S": "sem_give"}[kind] }({hnew})'
        elif op == 'give_isr':
            if len(args) != 2:
                return None
            out = f'bobo::os::sem_give_from_isr({hnew}, {args[1].new.strip()})'
        elif op == 'holder':
            if kind == 'S':
                return None
            out = f'bobo::os::{"rmutex_holder" if kind == "R" else "mutex_holder"}({hnew})'
        elif op == 'delete':
            out = f'bobo::os::{ {"M": "mutex_destroy", "R": "rmutex_destroy", "S": "sem_destroy"}[kind] }({hnew})'
        else:
            return None
        ctx.modules.add('os')
        return out
    return h


def mem_call(target, n_args, caps_idx, prefer=False):
    def h(ctx, name, args, *_):
        if len(args) != n_args:
            return None
        parts = [a.new.strip() for a in args]
        if prefer:
            if args[caps_idx - 1].s != '2':
                return None
            del parts[caps_idx - 1]
            idx = [caps_idx - 1, caps_idx]
        else:
            idx = [caps_idx] if caps_idx is not None else []
        for k in idx:
            c = caps(parts[k])
            if c is None:
                ctx.note(f'{name}: unknown MALLOC_CAP flag, left native')
                return None
            parts[k] = c
        ctx.modules.add('mem')
        return target + '(' + ', '.join(parts) + ')'
    return h


BOOL_RESULT = {  # wrappers that return bool where the native call returned pdTRUE / pdPASS
    'xTaskCreatePinnedToCore', 'xTaskCreate', 'xSemaphoreTake', 'xSemaphoreGive', 'xSemaphoreTakeRecursive',
    'xSemaphoreGiveRecursive', 'xSemaphoreGiveFromISR', 'xQueueSend', 'xQueueReceive',
}

HANDLERS = {
    'xTaskCreatePinnedToCore': h_spawn,
    'xTaskCreate': h_spawn,
    'vTaskDelete': h_task_delete,
    'vTaskDelay': h_delay,
    'taskYIELD': simple('bobo::os::yield', 0, 'os'),
    'xTaskGetCurrentTaskHandle': simple('bobo::os::current_task', 0, 'os'),
    'pcTaskGetName': h_task_name,
    'uxTaskGetStackHighWaterMark': simple('bobo::os::stack_low_water', 1, 'os'),
    'xTaskNotifyGive': simple('bobo::os::notify_give', 1, 'os'),
    'xTaskNotify': h_notify,
    'ulTaskNotifyTake': h_notify_take,
    'xSemaphoreCreateMutex': sem_call('create_mutex'),
    'xSemaphoreCreateRecursiveMutex': sem_call('create_rmutex'),
    'xSemaphoreCreateBinary': sem_call('create_binary'),
    'xSemaphoreTake': sem_call('take'),
    'xSemaphoreGive': sem_call('give'),
    'xSemaphoreTakeRecursive': sem_call('take_r'),
    'xSemaphoreGiveRecursive': sem_call('give_r'),
    'xSemaphoreGiveFromISR': sem_call('give_isr'),
    'xSemaphoreGetMutexHolder': sem_call('holder'),
    'vSemaphoreDelete': sem_call('delete'),
    'xQueueCreate': simple('bobo::os::queue_create', 2, 'os'),
    'vQueueDelete': simple('bobo::os::queue_destroy', 1, 'os'),
    'xQueueSend': simple('bobo::os::queue_send', 3, 'os', lambda c, a, p: p[:2] + [timeout(p[2])]),
    'xQueueReceive': simple('bobo::os::queue_recv', 3, 'os', lambda c, a, p: p[:2] + [timeout(p[2])]),
    'heap_caps_malloc': mem_call('bobo::mem::alloc', 2, 1),
    'heap_caps_calloc': mem_call('bobo::mem::calloc', 3, 2),
    'heap_caps_realloc': mem_call('bobo::mem::realloc', 3, 2),
    'heap_caps_aligned_alloc': mem_call('bobo::mem::alloc_aligned', 3, 2),
    'heap_caps_malloc_prefer': mem_call('bobo::mem::alloc_prefer', 4, 2, prefer=True),
    'heap_caps_calloc_prefer': mem_call('bobo::mem::calloc_prefer', 5, 3, prefer=True),
    'heap_caps_realloc_prefer': mem_call('bobo::mem::realloc_prefer', 5, 3, prefer=True),
    'heap_caps_free': mem_call('bobo::mem::free', 1, None),
    'heap_caps_get_free_size': mem_call('bobo::mem::free_size', 1, 0),
    'heap_caps_get_largest_free_block': mem_call('bobo::mem::largest_free_block', 1, 0),
    'heap_caps_get_minimum_free_size': mem_call('bobo::mem::min_free_size', 1, 0),
    'heap_caps_get_total_size': mem_call('bobo::mem::total_size', 1, 0),
}
MODULE_OF = {k: ('mem' if k.startswith('heap_caps') else 'os') for k in HANDLERS}
CALL_RE = re.compile(r'(?<![\w.>:])(' + '|'.join(sorted(HANDLERS, key=len, reverse=True)) + r')\s*\(')


def transform(text, code, ctx, only):
    out, pos, i = [], 0, 0
    while True:
        m = CALL_RE.search(code, i)
        if not m:
            break
        name = m.group(1)
        open_ = m.end() - 1
        close = match_paren(code, open_)
        if close < 0:
            break
        if MODULE_OF[name] not in only:
            i = m.end()
            continue
        args = []
        for s, e in split_args(code, open_ + 1, close):
            a = Arg(text[s:e], code[s:e])
            lead = len(a.code) - len(a.code.lstrip())
            tail = len(a.code.rstrip())
            a.new = transform(text[s + lead:s + tail], code[s + lead:s + tail], ctx, only)
            args.append(a)
        repl = HANDLERS[name](ctx, name, args, m.start(), text, code)
        if repl is None:
            # Leave this call native, but still convert what is inside its arguments.
            out.append(text[pos:open_ + 1])
            out.append(transform(text[open_ + 1:close], code[open_ + 1:close], ctx, only))
            pos = i = close
            continue
        end = close + 1
        if name in BOOL_RESULT:
            pol, ln = comparison(code, close)
            if pol:
                end += ln
                if pol < 0:
                    repl = '!' + repl
        ctx.changes += 1
        out.append(text[pos:m.start()])
        out.append(repl)
        pos = i = end
    out.append(text[pos:])
    return ''.join(out)


# ------------------------------------------------------------------------- whole-file token passes
def sub_code(text, pattern, repl):
    """Regex replacement over the code only (comments/literals excluded). repl(match, text) -> str|None."""
    code = mask(text)
    out, pos, n = [], 0, 0
    for m in re.finditer(pattern, code):
        r = repl(m, text)
        if r is None:
            continue
        out.append(text[pos:m.start()])
        out.append(r)
        pos = m.end()
        n += 1
    out.append(text[pos:])
    return ''.join(out), n


def token_pass(text, ctx, only):
    n_total = 0
    if 'os' in only:
        for pat, rep in [(r'\bTaskHandle_t\b', 'bobo::os::TaskHandle'),
                         (r'\bQueueHandle_t\b', 'bobo::os::QueueHandle')] + TYPE_OVERRIDES.get(ctx.rel, []):
            text, n = sub_code(text, pat, lambda m, t, rep=rep: rep)
            n_total += n

        # SemaphoreHandle_t <name>: variables, members, parameters, accessor functions.
        def sem_decl(m, t):
            kind = ctx.kinds.get(m.group(2))
            if kind is None:
                ctx.note(f'SemaphoreHandle_t {m.group(2)}: kind unknown, type left native')
                return None
            return KIND_TYPE[kind] + t[m.start(1):m.end(2)]
        text, n = sub_code(text, r'\bSemaphoreHandle_t(\s*\*?\s*(?:const\s+)?)([A-Za-z_]\w*)', sem_decl)
        n_total += n

        # TickType_t <name> = <init>: constants and default arguments, initializer converted with it.
        code = mask(text)
        out, pos = [], 0
        for m in re.finditer(r'\bTickType_t(\s+[A-Za-z_]\w*\s*=\s*)', code):
            e = expr_end(code, m.end())
            out.append(text[pos:m.start()])
            out.append('bobo::os::Ticks' + text[m.start(1):m.end(1)] + timeout(text[m.end():e]))
            pos = e
            n_total += 1
        out.append(text[pos:])
        text = ''.join(out)
        text, n = sub_code(text, r'\bTickType_t\b', lambda m, t: 'bobo::os::Ticks')
        n_total += n

        # Core / priority constants that feed a converted spawn().
        for ident in sorted(ctx.core_idents):
            news = iter(core_constant(FileCtx(ctx.rel, {}, mask(text)), ident) or [])

            def core_decl(m, t, ident=ident):
                v = next(news, None)
                return None if v is None else 'constexpr bobo::os::Core ' + ident + t[m.start(1):m.end(1)] + v
            text, n = sub_code(text, r'\bconstexpr\s+BaseType_t\s+' + ident + r'(\s*=\s*)[^;]+', core_decl)
            n_total += n
        for ident in sorted(ctx.prio_idents):
            text, n = sub_code(text, r'\bconstexpr\s+UBaseType_t(\s+' + ident + r'\b)',
                               lambda m, t: 'constexpr uint8_t' + t[m.start(1):m.end(1)])
            n_total += n
        if ctx.changes:
            text, n = sub_code(text, r'\bStackType_t\b', lambda m, t: 'bobo::os::StackWord')
            n_total += n
    if 'mem' in only and 'mem' in ctx.modules:
        # MALLOC_CAP_* that feed converted calls through a constant or a helper argument. Flags stored into a
        # struct field (configuration handed to an ESP-IDF component) keep the native spelling.
        def cap_tok(m, t):
            line_start = t.rfind('\n', 0, m.start()) + 1
            if re.search(r'(\.|->)\s*\w+\s*=\s*[^;]*$', mask(t[line_start:m.start()])):
                ctx.note(f'{m.group(0)} stored into an ESP-IDF config field, left native')
                return None
            # A flag passed to a heap_caps_* call that stays native (heap_caps_dump, ...) keeps its spelling.
            code, depth = mask(t[:m.start()]), 0
            for j in range(len(code) - 1, -1, -1):
                if code[j] == ')':
                    depth += 1
                elif code[j] == '(':
                    if depth == 0:
                        callee = re.search(r'(\w+)\s*$', code[:j])
                        if callee and callee.group(1).startswith('heap_caps_'):
                            return None
                        break
                    depth -= 1
                elif code[j] == ';' and depth == 0:
                    break
            return CAPS[m.group(0)]
        text, n = sub_code(text, r'\bMALLOC_CAP_(?:INTERNAL|SPIRAM|DMA|EXEC|8BIT|32BIT|DEFAULT)\b', cap_tok)
        n_total += n
    ctx.changes += n_total
    return text


# --------------------------------------------------------------------------------------- includes
def top_include_insert_pos(text):
    """Offset right after the last #include at #if-depth 0 before the first line of real code."""
    code = mask(text)
    depth, pos, offset = 0, None, 0
    for line in code.split('\n'):
        s = line.strip()
        end = offset + len(line) + 1
        if s.startswith('#'):
            d = re.match(r'#\s*(\w+)', s)
            kw = d.group(1) if d else ''
            if kw in ('if', 'ifdef', 'ifndef'):
                depth += 1
            elif kw == 'endif':
                depth -= 1
            elif kw == 'include' and depth == 0:
                pos = min(end, len(text))
        elif s:
            break
        offset = end
    return pos


def ensure_include(text, header):
    if re.search(r'^[ \t]*#[ \t]*include[ \t]*<' + re.escape(header) + '>', text, re.M):
        return text
    pos = top_include_insert_pos(text)
    line = f'#include <{header}>\n'
    if pos is None:
        m = re.search(r'^[ \t]*#[ \t]*pragma[ \t]+once[^\n]*\n', text, re.M)
        pos = m.end() if m else 0
        line = '\n' + line if m else line + '\n'
    return text[:pos] + line + text[pos:]


def swap_include(text, native_re, still_native, header):
    """Native includes no longer needed -> one bobo include in the place of the first (same #if block)."""
    m = native_re.search(text)
    if m and not still_native:
        first = m.start()
        text = native_re.sub('', text)
        if not re.search(r'^[ \t]*#[ \t]*include[ \t]*<' + re.escape(header) + '>', text, re.M):
            text = text[:first] + f'#include <{header}>\n' + text[first:]
        return text
    return ensure_include(text, header)


def fix_includes(text, ctx):
    code = mask(text)
    if 'bobo::os::' in code:
        text = swap_include(text, FREERTOS_INCLUDE, bool(FREERTOS_ID.search(code)), 'bobo/os.h')
    code = mask(text)
    if 'bobo::mem::' in code:
        text = swap_include(text, HEAP_INCLUDE, bool(HEAP_ID.search(code)), 'bobo/mem.h')
    return text


# ---------------------------------------------------------------------------------------------- log
LOG_KEEP = re.compile(r'\b(Serial\d?|logSerial|MySerialImpl|getLastLogs|clearLastLogs|sanitizeLogHead|'
                      r'LOG_SERIAL_HAS_TX_TIMEOUT)\b')
ARDUINO_ID = re.compile(
    r'(?<![\w:.>])(millis|micros|delay|delayMicroseconds|yield|pinMode|digitalRead|digitalWrite|analogRead\w*|'
    r'analogWrite\w*|attachInterrupt\w*|detachInterrupt|interrupts|noInterrupts|tone|noTone|pulseIn|shiftIn|'
    r'shiftOut|random|randomSeed|map|constrain|radians|degrees|sq|bit|bitRead|bitSet|bitClear|bitWrite|lowByte|'
    r'highByte|word|ps_malloc|ps_calloc|ps_realloc|temperatureRead|setCpuFrequencyMhz|getCpuFrequencyMhz|'
    r'getXtalFrequencyMhz|getApbFrequency|digitalPinToInterrupt|log_[deivw]|isDigit|isAlpha|isAlphaNumeric|'
    r'isSpace|isWhitespace|isUpperCase|isLowerCase|isHexadecimalDigit|isPunct|isPrintable|isControl|isGraph|'
    r'isAscii|toLowerCase|toUpperCase|min|max|abs|round|isnan|isinf|floor|ceil|sqrt|pow|fabs|fmod|sin|cos|tan|'
    r'atan|atan2|exp|log|log10|log2|trunc|lround|hypot|fmin|fmax)\s*\(|'
    r'\b(String|StringSumHelper|HardwareSerial|HWCDC|USBCDC|Print|Printable|Stream|Wire\d?|TwoWire|SPI|SPIClass|'
    r'SPISettings|IPAddress|WiFi\w*|Client|Server|Udp|ESP|EspClass|PSTR|PROGMEM|pgm_read_\w+|byte|boolean|HIGH|'
    r'LOW|INPUT|OUTPUT|INPUT_PULLUP|INPUT_PULLDOWN|LSBFIRST|MSBFIRST|RISING|FALLING|CHANGE|PI|HALF_PI|TWO_PI|'
    r'DEG_TO_RAD|RAD_TO_DEG|EULER|ARDUINO_ISR_ATTR|NOT_A_PIN|xPortGetCoreID|F|esp_\w+|ESP_\w+|IRAM_ATTR|'
    r'DRAM_ATTR|RTC_\w+|EXT_RAM_\w+|gpio_\w+|GPIO_\w+|configASSERT|LED_BUILTIN|A\d+)\b')
# Standard headers a file may have received through Arduino.h / Logging.h; added explicitly on the switch.
STD_HEADERS = [
    (r'\b(?:mem(?:cpy|set|move|cmp|chr)|str(?:len|n?cmp|n?cpy|n?cat|r?chr|str|n?dup|n?casecmp|tok_r|nlen|c?spn|'
     r'error|pbrk|coll))\s*\(', 'cstring'),
    (r'\b(?:v?s?n?printf|sscanf|fopen|fclose|fread|fwrite|fputs|puts|fprintf|FILE|EOF)\b', 'cstdio'),
    (r'(?<![\w:.>])(?:malloc|calloc|realloc|free|atoi|atol|atof|strto\w+|qsort|bsearch|getenv|abort|rand|srand)'
     r'\s*\(', 'cstdlib'),
    (r'\b(?:u?int(?:8|16|32|64|ptr|max)_t|u?int_(?:least|fast)\d+_t|U?INT\d+_(?:MAX|MIN)|SIZE_MAX|UINTPTR_MAX)\b',
     'cstdint'),
    (r'\b(?:size_t|ptrdiff_t|nullptr_t|offsetof|max_align_t)\b', 'cstddef'),
    (r'\bstd::(?:min|max|sort|stable_sort|find|find_if|swap|clamp|fill|fill_n|copy|copy_n|reverse|lower_bound|'
     r'upper_bound|min_element|max_element|remove|remove_if|any_of|all_of|none_of|count|count_if|unique|transform|'
     r'equal|rotate|binary_search|minmax|for_each|partition|nth_element|search|mismatch|replace|move_backward)\b',
     'algorithm'),
    (r'\bstd::(?:string|to_string|sto[iulfd]\w*|getline|basic_string)\b', 'string'),
    (r'\bstd::string_view\b', 'string_view'),
    (r'\bstd::(?:sqrt|floor|ceil|pow|abs|fabs|round|lround|isnan|isinf|isfinite|fmod|sin|cos|tan|atan2?|exp|log2?|'
     r'log10|trunc|hypot|fmin|fmax|lrint|nearbyint|signbit|copysign)\b|\b(?:sqrtf|floorf|ceilf|powf|fabsf|roundf|'
     r'lroundf|sinf|cosf|tanf|atan2?f|expf|logf|log2f|log10f|fminf|fmaxf|truncf|fmodf|hypotf|NAN|INFINITY|M_PI)\b',
     'cmath'),
    (r'\bstd::(?:move|forward|pair|make_pair|exchange|declval|index_sequence|in_place)\b', 'utility'),
    (r'\bstd::(?:unique_ptr|make_unique|shared_ptr|make_shared|weak_ptr|default_delete|addressof)\b', 'memory'),
    (r'\bstd::vector\b', 'vector'), (r'\bstd::array\b', 'array'), (r'\bstd::(?:function|ref|cref|hash)\b', 'functional'),
    (r'\bstd::atomic\w*\b|\bstd::memory_order\w*', 'atomic'), (r'\bstd::(?:optional|nullopt)\b', 'optional'),
    (r'\bstd::initializer_list\b', 'initializer_list'), (r'\bstd::numeric_limits\b', 'limits'),
    (r'\bstd::nothrow\b', 'new'), (r'\bva_(?:list|start|end|arg|copy)\b', 'cstdarg'),
    (r'\b(?:time_t|localtime_r|gmtime_r|mktime|strftime|difftime|struct\s+tm)\b|(?<![\w:.>])time\s*\(', 'ctime'),
    (r'(?<![\w:.>])(?:isdigit|isalpha|isalnum|isspace|isupper|islower|isxdigit|ispunct|isprint|tolower|toupper)\s*\(',
     'cctype'),
    (r'(?<![\w:.>])assert\s*\(', 'cassert'),
    (r'\bstd::unordered_map\b', 'unordered_map'), (r'\bstd::unordered_set\b', 'unordered_set'),
    (r'\bstd::map\b', 'map'), (r'\bstd::set\b', 'set'), (r'\bstd::deque\b', 'deque'), (r'\bstd::list\b', 'list'),
    (r'\bstd::(?:tuple|tie|get)\b', 'tuple'), (r'\bstd::(?:variant|visit|holds_alternative)\b', 'variant'),
    (r'\bstd::span\b', 'span'), (r'\bstd::(?:mutex|lock_guard|unique_lock)\b', 'mutex'),
    (r'\bstd::(?:is_\w+|enable_if\w*|conditional\w*|remove_\w+|decay\w*|underlying_type\w*|integral_constant)\b',
     'type_traits'),
]


def log_pass(text, ctx):
    if not ctx.rel.endswith('.cpp'):
        return text
    code = mask(text)
    m = LOGGING_INCLUDE.search(text)
    if not m or code[m.start():m.end(1)] != m.group(1):
        return text
    if LOG_KEEP.search(code):
        ctx.note('log: uses the Serial shim / crash-log API, keeps <Logging.h>')
        return text
    hit = ARDUINO_ID.search(code)
    if hit:
        ctx.note(f'log: uses Arduino.h ({hit.group(0).strip()[:24]}), keeps <Logging.h>')
        return text
    includes = set(re.findall(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', text, re.M))
    if FREERTOS_ID.search(code) and not any(i.startswith('freertos/') or i == 'bobo/os.h' for i in includes):
        ctx.note('log: uses FreeRTOS through Arduino.h, keeps <Logging.h>')
        return text
    if HEAP_ID.search(code) and not ({'esp_heap_caps.h', 'bobo/mem.h'} & includes):
        ctx.note('log: uses heap_caps through Arduino.h, keeps <Logging.h>')
        return text
    text = text[:m.start()] + m.group(1) + '<bobo/log.h>' + text[m.end():]
    need = sorted({h for p, h in STD_HEADERS if re.search(p, code) and h not in includes})
    if need:
        line_end = text.index('\n', m.start()) + 1
        text = text[:line_end] + ''.join(f'#include <{h}>\n' for h in need) + text[line_end:]
    ctx.modules.add('log')
    ctx.changes += 1
    return text


# -------------------------------------------------------------------------------- host tests
# The host tests under test/ compile production sources against per-test stubs or read them as text.
# Since bobo-hal has a host backend (lib/bobo-hal/host: the bobo-hal functions become plain declarations;
# a test links lib/bobo-hal/host/bobo_hal_host.cpp and/or defines the ones it fakes), those files are
# converted like all others and the tests build with -I lib/bobo-hal/include -I lib/bobo-hal/host. The
# report lists them. HOST_PINS: files that still stay unchanged, with the reason (none at the moment).
# --pin-host-tests restores the step-2 behaviour (every file a test compiles or reads, plus the project
# headers they include, left unchanged), for comparison.
HOST_PINS = {}
TEST_EXTS = ('.py', '.sh', '.txt', '.cmake', '.cpp', '.cc', '.c', '.h', '.hpp', '.inc')
INCLUDE_RE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)


def host_test_pins(root, files):
    by_base = {}
    for _, rel in files:
        by_base.setdefault(rel.rsplit('/', 1)[-1], []).append(rel)
    words = set()
    for dp, dns, fns in os.walk(os.path.join(root, 'test')):
        dns[:] = [d for d in dns if d != 'epubs']
        for fn in fns:
            if fn.endswith(TEST_EXTS):
                with open(os.path.join(dp, fn), 'rb') as f:
                    words.update(re.findall(r'[\w.-]+\.(?:cpp|h|hpp)\b', f.read().decode('utf-8', errors='replace')))
    pinned = {rel for base in words for rel in by_base.get(base, [])}
    # Close over the project headers those files include.
    path_of = dict((rel, path) for path, rel in files)
    suffix_index = {}
    for rel in path_of:
        parts = rel.split('/')
        for k in range(1, len(parts) + 1):
            suffix_index.setdefault('/'.join(parts[-k:]), []).append(rel)
    todo = list(pinned)
    while todo:
        rel = todo.pop()
        with open(path_of[rel], 'rb') as f:
            text = f.read().decode('utf-8', errors='replace')
        for inc in INCLUDE_RE.findall(text):
            for target in suffix_index.get(inc, []):
                if target not in pinned:
                    pinned.add(target)
                    todo.append(target)
    return pinned


# -------------------------------------------------------------------------------------- driver
def walk(root):
    for top in ('src', 'lib'):
        for dp, dns, fns in os.walk(os.path.join(root, top)):
            rel_dir = os.path.relpath(dp, root).replace('\\', '/')
            if any(rel_dir == d or rel_dir.startswith(d + '/') for d in EXCLUDE_DIRS):
                dns[:] = []
                continue
            dns.sort()
            for fn in sorted(fns):
                if fn.endswith(EXTS):
                    rel = rel_dir + '/' + fn
                    if rel not in EXCLUDE_FILES:
                        yield os.path.join(dp, fn), rel


CREATE_RE = re.compile(r'(\w+)\s*(?:=|\()\s*xSemaphoreCreate(Mutex|RecursiveMutex|Binary|Counting)\s*\(')
USE_RE = re.compile(r'\b(xSemaphoreTakeRecursive|xSemaphoreGiveRecursive|xSemaphoreGiveFromISR)\s*\(')
DONE_CREATE_RE = re.compile(r'(\w+)\s*(?:=|\()\s*bobo::os::(mutex_create|rmutex_create|sem_create_binary|'
                            r'sem_create_counting)\s*\(')
DONE_DECL_RE = re.compile(r'\bbobo::os::(MutexHandle|RecursiveMutexHandle|SemaphoreHandle)\s*\*?\s*(?:const\s+)?'
                          r'([A-Za-z_]\w*)')


def collect_kinds(files):
    """Per file stem (path without extension): handle key -> {kinds}, from creation sites and unambiguous uses
    (and, on a re-run, from what an earlier run already converted)."""
    by_stem = {}
    for path, rel in files:
        with open(path, 'rb') as f:
            code = mask(f.read().decode('utf-8', errors='replace'))
        d = by_stem.setdefault(rel.rsplit('.', 1)[0], {})
        for m in CREATE_RE.finditer(code):
            d.setdefault(m.group(1), set()).add({'Mutex': 'M', 'RecursiveMutex': 'R'}.get(m.group(2), 'S'))
        for m in DONE_CREATE_RE.finditer(code):
            d.setdefault(m.group(1), set()).add({'mutex_create': 'M', 'rmutex_create': 'R'}.get(m.group(2), 'S'))
        for m in DONE_DECL_RE.finditer(code):
            d.setdefault(m.group(2), set()).add({'MutexHandle': 'M', 'RecursiveMutexHandle': 'R'}.get(m.group(1), 'S'))
        for m in USE_RE.finditer(code):
            close = match_paren(code, m.end() - 1)
            spans = split_args(code, m.end(), close)
            if spans:
                key = last_ident(code[spans[0][0]:spans[0][1]])
                d.setdefault(key, set()).add('S' if m.group(1) == 'xSemaphoreGiveFromISR' else 'R')
    return by_stem


def kinds_for(rel, by_stem):
    stem = rel.rsplit('.', 1)[0]
    out = {k: next(iter(v)) for k, v in by_stem.get(stem, {}).items() if len(v) == 1}
    out.update(SEM_OVERRIDES.get(stem + '.cpp', {}))
    return out


REMAIN_RE = re.compile(FREERTOS_ID.pattern + '|' + HEAP_ID.pattern)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('root')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    ap.add_argument('--only', default='os,mem,log')
    ap.add_argument('--pin-host-tests', action='store_true')
    opt = ap.parse_args()
    only = set(opt.only.split(','))
    files = list(walk(opt.root))
    by_stem = collect_kinds(files)
    tested = host_test_pins(opt.root, files)
    pinned = tested if opt.pin_host_tests else set(HOST_PINS)
    changed, total, remaining, pinned_hits = [], 0, [], []
    for path, rel in files:
        if rel in pinned:
            with open(path, 'rb') as f:
                code = mask(f.read().decode('utf-8', errors='replace'))
            left = sorted({m.group(0) for m in REMAIN_RE.finditer(code)})
            has_log = bool(LOGGING_INCLUDE.search(code)) and rel.endswith('.cpp')
            if left or has_log:
                pinned_hits.append(f'  {rel}: {" ".join(left)}{" [Logging.h]" if has_log else ""}')
            continue
        with open(path, 'rb') as f:
            text = f.read().decode('utf-8')
        eol = '\r\n' if '\r\n' in text else '\n'
        text = text.replace('\r\n', '\n')
        code = mask(text)
        ctx = FileCtx(rel, kinds_for(rel, by_stem), code)
        new = transform(text, code, ctx, only)
        new = token_pass(new, ctx, only)
        if ctx.changes:
            new = fix_includes(new, ctx)
        if 'log' in only:
            new = log_pass(new, ctx)
        if new != text:
            total += ctx.changes
            changed.append(f'{rel}: {ctx.changes} change(s) [{",".join(sorted(ctx.modules))}]')
            if not opt.dry_run:
                with open(path, 'wb') as f:
                    f.write(new.replace('\n', eol).encode('utf-8'))
        left = sorted({m.group(0) for m in REMAIN_RE.finditer(mask(new))})
        notes = sorted(set(ctx.notes))
        if left or notes:
            remaining.append((rel, left, notes))
    lines = [f'hal_codemod: {len(changed)} file(s) changed, {total} change(s)'
             f'{" (dry run)" if opt.dry_run else ""}', ''] + changed
    lines += ['', 'Remaining native identifiers / notes per file (left alone on purpose or not recognised):']
    for rel, left, notes in remaining:
        lines.append(f'  {rel}: {" ".join(left)}')
        lines += [f'      - {n}' for n in notes]
    hosted = sorted(c.split(':', 1)[0] for c in changed if c.split(':', 1)[0] in tested)
    lines += ['', f'Converted files that host tests compile or read ({len(hosted)} of the {len(tested)} files named '
                  f'by test/** or included by such a file; their tests use lib/bobo-hal/host):']
    lines += [f'  {r}' for r in hosted]
    if pinned:
        why = 'compiled or read by test/**, --pin-host-tests' if opt.pin_host_tests else 'HOST_PINS'
        lines += ['', f'Left unchanged ({len(pinned)} files, {why}). Those with native uses:'] + pinned_hits
        lines += [f'  {r}: {HOST_PINS[r]}' for r in sorted(HOST_PINS) if not opt.pin_host_tests]
    lines += ['', 'Excluded directories:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_DIRS.items())]
    lines += ['Excluded files:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_FILES.items())]
    if opt.report:
        with open(opt.report, 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines[:len(changed) + 2]))


if __name__ == '__main__':
    main()
