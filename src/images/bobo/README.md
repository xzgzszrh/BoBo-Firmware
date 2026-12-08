# BoBo artwork

`logo-source.png` is the supplied brand logo. `reading-world-source.png` and
`graduation-source.png` are the two supplied wallpaper originals. The former
single castle wallpaper has been removed from the firmware and setup preview.

Run `python3 scripts/generate_bobo_assets.py` to rebuild the assets. The generator
removes all typography from both wallpapers, including BoBo lettering, captions,
year numbers and associated typographic rules. It keeps illustration details
such as paper strokes and clock hands. The mask coordinates target the original
1024 x 1536 images and reject unexpected source dimensions.

The wallpapers are proportionally cropped to480 x800 and converted to pure
black/white with no dithering or paper texture. Both PNG previews and 1-bit BMP
files are generated. The setup-page preview uses the reading-world image.

Each firmware wallpaper uses48000 bytes of immutable raster data in flash.
Rendering uses the existing framebuffer without allocating another image buffer.
Sleep chooses a wallpaper excluding the preceding choice and persists its index
in `state.json`; with two images they alternate after a random first selection.
The pool is independent of the custom SD wallpaper history.
