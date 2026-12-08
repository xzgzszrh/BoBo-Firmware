# Lucide layout-grid

The apps orb uses **layout-grid** from Lucide **0.468.0**, licensed under ISC.
The SVG geometry is unchanged; its stroke is drawn in white over the orb.

- Upstream: https://github.com/lucide-icons/lucide/tree/0.468.0
- Icon: https://raw.githubusercontent.com/lucide-icons/lucide/0.468.0/icons/layout-grid.svg
- License: https://raw.githubusercontent.com/lucide-icons/lucide/0.468.0/LICENSE
- Bundled license: [LICENSE](LICENSE)

Run `python scripts/generate_apps_orb_icon.py` to regenerate
`src/components/icons/appsOrbIcon.h`. `--check` verifies the checked-in result.
The generator converts the SVG's centered rectangle strokes to the renderer's
inside-stroke bounds. Rendering uses the same vector geometry on both boards,
scaled to a 40 px (S3) or 48 px (S31) box; no runtime SVG parser or heap buffer is
needed. The round button, placement and hit target stay unchanged.
