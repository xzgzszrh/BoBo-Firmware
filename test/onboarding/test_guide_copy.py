"""Offline checks for the first-run guide. Run with Python + Pillow, no SD fonts or board."""
from pathlib import Path
import re
import sys
import unittest

from PIL import ImageFont

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
from embed_base_font import FONT, cmap_codepoints
from gen_i18n import parse_yaml_file

GUIDE = (ROOT / 'src/activities/onboarding/OnboardingActivity.cpp').read_text(encoding='utf-8')
LOCALES = {name: parse_yaml_file(ROOT / f'lib/I18n/translations/{name}.yaml')
           for name in ('chinese', 'chinese_traditional', 'english')}


class FirstRunCopy(unittest.TestCase):
    def test_every_label_is_local_and_available_before_font_setup(self):
        base = cmap_codepoints((ROOT / FONT).read_bytes())
        for name, strings in LOCALES.items():
            for key in set(re.findall(r'\btr\((STR_\w+)\)', GUIDE)):
                with self.subTest(language=name, key=key):
                    text = strings[key]
                    self.assertTrue(text.strip())
                    self.assertFalse({c for c in text if not c.isspace() and ord(c) not in base})

    def test_lessons_fit_without_losing_the_last_instruction(self):
        # drawFrame has four body rows and a one-line title. Use the shipped face,
        # rounding fractional ppem up (BuiltinFonts/TtfEpdFont), at both densities.
        for width, body_px, title_px in ((432, 21, 25), (605, 28, 35)):
            body = ImageFont.truetype(str(ROOT / FONT), body_px)
            title = ImageFont.truetype(str(ROOT / FONT), title_px)
            for name, strings in LOCALES.items():
                for key in ('STR_GUIDE_HOME_TOUCH', 'STR_GUIDE_CAPSULE_BODY', 'STR_GUIDE_APPS_BODY'):
                    with self.subTest(language=name, key=key, width=width):
                        lines = strings[key].splitlines()
                        self.assertLessEqual(len(lines), 4)
                        for line in lines:
                            self.assertLessEqual(body.getlength(line), width, line)
                for key in ('STR_GUIDE_CAPSULE_TITLE', 'STR_GUIDE_APPS_TITLE'):
                    with self.subTest(language=name, key=key, width=width):
                        self.assertLessEqual(title.getlength(strings[key]), width)
                for key in ('STR_TODAY_FOCUS_PICKER', 'STR_HOME3_LOWER_PICKER'):
                    with self.subTest(language=name, key=key, width=width):
                        self.assertLessEqual(body.getlength(strings[key]), width * 288 / 432)

    def test_usb_font_hint_fits_its_two_lines(self):
        for width, size in ((432, 17), (605, 24)):
            small = ImageFont.truetype(str(ROOT / FONT), size)
            for name, strings in LOCALES.items():
                with self.subTest(language=name, width=width):
                    if 'STR_GUIDE_FONTS_USB_HINT' not in strings:
                        self.skipTest('USB font import (feature/font-usb-255) is not in this build')
                    text = strings['STR_GUIDE_FONTS_USB_HINT']
                    self.assertIn('USB', text)
                    # Find a legal word/CJK boundary where both halves fit. The
                    # greedy wrap can take at least that much on the first row.
                    self.assertTrue(any(small.getlength(text[:i].rstrip()) <= width and
                                        small.getlength(text[i:].lstrip()) <= width
                                        for i in range(1, len(text))
                                        if text[i].isspace() or '一' <= text[i] <= '鿿'), text)


if __name__ == '__main__':
    unittest.main()
