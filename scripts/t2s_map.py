"""Traditional -> simplified for one character, from Windows (LCMapStringEx, LCMAP_SIMPLIFIED_CHINESE).

Shared by generate_system_fonts.py (which Traditional forms get a resident UI
glyph) and generate_t2s_table.py (which ones the renderer draws as their
simplified form), so both run on Windows only.
"""
import ctypes
import sys

if sys.platform != 'win32':
    raise SystemExit('The traditional/simplified mapping needs Windows (LCMapStringEx)')

LCMAP_SIMPLIFIED_CHINESE = 0x02000000
_lcmap = ctypes.WinDLL('kernel32', use_last_error=True).LCMapStringEx
_lcmap.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_wchar_p, ctypes.c_int, ctypes.c_wchar_p, ctypes.c_int,
                   ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
_lcmap.restype = ctypes.c_int


def simplified(ch):
    buf = ctypes.create_unicode_buffer(8)
    n = _lcmap('zh-CN', LCMAP_SIMPLIFIED_CHINESE, ch, 1, buf, len(buf), None, None, None)
    return buf.value[:n] if n > 0 else ''
