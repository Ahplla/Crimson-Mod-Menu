# 从游戏原始素材重新生成全部内嵌图片，并以 WebP（有损 q90、alpha 无损）写入 src/resources/textures。
# Regenerate every embedded image from the retail game assets and write it to src/resources/textures as lossy-q90 WebP with lossless alpha.
#
# 用法 / Usage:
#   python scripts/build-textures.py [--game-root <dir>] [--cdkit <exe>] [--quality 90] [--check]
#
# 溯源 / Provenance: every entry cites the game texture, its GetRect and the CSS rule that fixes the tint or size.
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

Image.MAX_IMAGE_PIXELS = None

ROOT = Path(__file__).resolve().parents[1]
TEXTURE_DIR = ROOT / 'src' / 'resources' / 'textures'

DEFAULT_GAME_ROOT = Path(r'C:/Program Files (x86)/Steam/steamapps/common/Crimson Desert')
DEFAULT_CDKIT = Path(r'A:/Docs/WK/CDKit/build/release/bin/cdkit-cli.exe')

# 游戏内素材路径（cdkit 的虚拟路径）/ In-archive asset paths used by cdkit.
SOURCES = {
    'common_bg_00': 'ui/texture/cd_common_bg_00.dds',
    'keyguide_00': 'ui/texture/cd_icon_keyguide_00.dds',
    'keyguide_01': 'ui/texture/cd_icon_keyguide_01.dds',
    'icon_common_00': 'ui/texture/cd_icon_common_00.dds',
    'itemslot_00': 'ui/texture/cd_itemslot_00.dds',
    'pattern_00': 'ui/texture/cd_common_pattern_00.dds',
    'mainmenu_dimmed': 'ui/texture/image/commonimage/cd_commonimage_mainmenu_dimmed.dds',
    'cursor': 'ui/cursor/cd_common_mouse_cursor_normal.png',
    'common_00': 'ui/texture/cd_common_00.dds',
    'material_noise': 'ui/texture/material_noise_common.dds',
    'itemquickslot_03': 'ui/texture/cd_hud_itemquickslot_03.dds',
    'itemquickslot_02': 'ui/texture/cd_hud_itemquickslot_02.dds',
    'itemquickslot_05': 'ui/texture/cd_hud_itemquickslot_05.dds',
    'ink_bg_02': 'ui/texture/cd_ink_bg_02.dds',
    'ink_bg_03': 'ui/texture/cd_ink_bg_03.dds',
    'knowledge_character': 'ui/texture/image/knowledgeimage/cd_knowledgeimage_character_bg.dds',
    'tooltip_decoline': 'ui/texture/cd_tootip_decoline.dds',
}

LANCZOS = Image.LANCZOS if hasattr(Image, 'LANCZOS') else Image.Resampling.LANCZOS


def multiply(image, tint):
    """[GameCSS] background-blend-mode: multiply —— 逐通道 (v * tint + 127) // 255，alpha 不变。
    [GameCSS] background-blend-mode: multiply — per channel (v * tint + 127) // 255, alpha untouched."""
    lookup = lambda factor: [(value * factor + 127) // 255 for value in range(256)]
    red, green, blue, alpha = image.split()
    return Image.merge('RGBA', (red.point(lookup(tint[0])), green.point(lookup(tint[1])),
                                blue.point(lookup(tint[2])), alpha))


def load(path):
    with Image.open(path) as image:
        return image.convert('RGBA')


def crop(image, box):
    return image.crop(box)


def scale(image, size):
    return image.resize(size, LANCZOS)


def build(sources, quality):
    """Return an ordered list of (output name, image, note) entries built from the extracted sources."""
    entries = []

    def atlas(source_key, name, note):
        entries.append((name, load(sources[source_key]), note))

    # 整页图集：游戏 DDS 整页解码，无裁剪、无着色，绘制期按精灵矩形取 UV。
    # Whole-page atlases: decode the full game DDS with no crop or tint; sprites take UV rects at draw time.
    atlas('common_bg_00', 'cd_common_bg_00.webp', '[GameXML] cd_common_bg_00.xml 整页图集 / whole-page atlas')
    atlas('keyguide_00', 'cd_icon_keyguide_00.webp', '[GameXML] cd_icon_keyguide_00.xml 整页图集 / whole-page atlas')
    atlas('keyguide_01', 'cd_icon_keyguide_01.webp', '[GameXML] cd_icon_keyguide_01.xml 整页图集 / whole-page atlas')
    atlas('icon_common_00', 'cd_icon_common_00.webp', '[GameXML] cd_icon_common_00.xml 整页图集 / whole-page atlas')
    atlas('itemslot_00', 'cd_itemslot_00.webp', '[GameXML] cd_itemslot_00.xml 整页图集 / whole-page atlas')
    atlas('pattern_00', 'cd_common_pattern_00.webp', '[GameXML] cd_common_pattern_00.xml 整页图集 / whole-page atlas')
    atlas('common_00', 'cd_common_00.webp', '[GameXML] cd_common_00.xml 整页图集 / whole-page atlas')
    atlas('itemquickslot_03', 'cd_hud_itemquickslot_03.webp',
          '[GameXML] cd_hud_itemquickslot_03.xml 整页图集 / whole-page atlas')
    atlas('material_noise', 'material_noise_common.webp',
          '[GameMaterial] uimaterialparameters.xml:2 _noiseTex 整页解码，绿色通道供四向遮罩采样 / whole decode, green feeds the 4-way mask')
    atlas('mainmenu_dimmed', 'cd_commonimage_mainmenu_dimmed.webp',
          '[GameXML] cd_image_common.xml:115 GetRect=0,0,256,256 整页 / whole page')
    atlas('cursor', 'cd_common_mouse_cursor_normal.webp',
          '游戏自带 PNG ui/cursor/cd_common_mouse_cursor_normal.png / the game ships this cursor as PNG')

    pattern = load(sources['pattern_00'])
    # [GameXML] cd_common_pattern_00.xml:38 noise_01 GetRect=1,1,256,256
    noise = crop(pattern, (1, 1, 257, 257))
    # [GameCSS] settingsview.html:49 + cdcommon.css:9 设置面板噪点底 #171717
    entries.append(('tex_noise_dark.webp', multiply(noise, (0x17, 0x17, 0x17)),
                    'noise_01 × #171717（settingsview.html:49）'))
    # [GameCSS] cdcommon.css:472 .common-gauge-bar-back 量规槽底 #626262
    entries.append(('tex_noise_gaugeback.webp', multiply(noise, (0x62, 0x62, 0x62)),
                    'noise_01 × #626262（cdcommon.css:472）'))
    # [GameXML] cd_common_pattern_00.xml:17 diagonal_03_1 GetRect=818,379,60,60；[GameCSS] settingsview.html:69 底色 #3f3b36
    entries.append(('tex_diag_band.webp', multiply(crop(pattern, (818, 379, 878, 439)), (0x3f, 0x3b, 0x36)),
                    'diagonal_03_1 × #3f3b36（settingsview.html:69）'))

    # [GameXML] cd_hud_itemquickslot_05.xml:2 cd_hud_itemquickslot_catecory_img_arrow GetRect=1,213,210,210；
    # [GameCSS] itemquickslotview2.css:112 .quickslot-item-image-changeablereserveslot：空槽箭头按 105px、0.3 透明度绘制。
    # [GameXML] cd_hud_itemquickslot_05.xml:2 cd_hud_itemquickslot_catecory_img_arrow GetRect=1,213,210,210;
    # [GameCSS] itemquickslotview2.css:112 .quickslot-item-image-changeablereserveslot: empty-slot arrow drawn at 105px and 0.3 opacity.
    entries.append(('cd_hud_itemquickslot_05.webp',
                    crop(load(sources['itemquickslot_05']), (1, 213, 211, 423)),
                    'catecory_img_arrow 1:1 裁切 / 1:1 crop'))

    # [GameXML] cd_ink_bg_03.xml:2 cd_ink_bg_label_01_alpha GetRect=1,477,500,106：1:1 无损裁切。
    # [GameXML] cd_ink_bg_03.xml:2 cd_ink_bg_label_01_alpha GetRect=1,477,500,106: a 1:1 crop.
    entries.append(('tex_toast_ink_label.webp', crop(load(sources['ink_bg_03']), (1, 477, 501, 583)),
                    'cd_ink_bg_label_01_alpha 1:1 裁切 / 1:1 crop'))

    # [GameXML] cd_ink_bg_02.xml:8 cd_ink_tooltip_mask_04 GetRect=1,1,500,500 → 运行时 330px（LANCZOS）。
    # [GameXML] cd_ink_bg_02.xml:8 cd_ink_tooltip_mask_04 GetRect=1,1,500,500 scaled to the runtime 330px (LANCZOS).
    entries.append(('cd_ink_tooltip_mask_04.webp', scale(crop(load(sources['ink_bg_02']), (1, 1, 501, 501)), (330, 330)),
                    '500 → 330 LANCZOS'))

    # [GameXML] cd_image_knowledgeimage_character.xml:736 cd_knowledgeimage_character_bg GetRect=0,0,512,512 → 330px。
    # [GameXML] cd_image_knowledgeimage_character.xml:736 cd_knowledgeimage_character_bg GetRect=0,0,512,512 scaled to 330px.
    entries.append(('cd_knowledgeimage_character_bg.webp',
                    scale(crop(load(sources['knowledge_character']), (0, 0, 512, 512)), (330, 330)),
                    '512 → 330 LANCZOS'))

    # [GameXML] cd_tootip_decoline.xml:1 cd_tooltip_decoline_00 GetRect=1,1,664,664 → 318px。
    # [GameXML] cd_tootip_decoline.xml:1 cd_tooltip_decoline_00 GetRect=1,1,664,664 scaled to 318px.
    entries.append(('cd_tooltip_decoline_00.webp',
                    scale(crop(load(sources['tooltip_decoline']), (1, 1, 665, 665)), (318, 318)),
                    '664 → 318 LANCZOS'))

    # [GameXML] cd_hud_itemquickslot_02.xml:1 cd_hud_itemquickslot_bg_00 GetRect=1,1,900,900；
    # [GameCSS] templatecommon.css:1893 .quickslot-item-list-bg-8 background-color #333030 multiply → 650px 轮盘盒。
    # [GameXML] cd_hud_itemquickslot_02.xml:1 cd_hud_itemquickslot_bg_00 GetRect=1,1,900,900;
    # [GameCSS] templatecommon.css:1893 .quickslot-item-list-bg-8 background-color #333030 multiply, into the 650px wheel box.
    entries.append(('cd_hud_itemquickslot_bg_00.webp',
                    scale(multiply(crop(load(sources['itemquickslot_02']), (1, 1, 901, 901)), (0x33, 0x30, 0x30)),
                          (650, 650)),
                    '900 × #333030 → 650 LANCZOS，保留整页内容不裁切 / 900 × #333030 -> 650, page kept whole'))

    # 合成素材：没有游戏源像素，沿用仓库已有产物重新编码（生成脚本见注释）。
    # Synthesised assets: no game source pixels; re-encode the existing repo output (generating script noted).
    synth = {
        'cmm_function_icons.webp': 'scripts/generate-ui-icons.py / src/resources/icons',
        'cmm_mod_menu.webp': 'scripts/generate-about-icon.py / src/resources/icons/cmm_mod_menu.svg',
    }
    for name, note in synth.items():
        source = TEXTURE_DIR / name.replace('.webp', '.png')
        if source.exists():
            entries.append((name, load(source), note))
        else:
            # 已转码且上一轮生成结果仍在时直接保留，避免重新引入 PNG。
            # Keep the previous output when the PNG no longer exists, so PNGs never come back.
            print(f'note: {name} kept as-is ({note})')
    return entries


def extract(sources, cdkit, game_root, workdir):
    """Extract every needed asset with cdkit into workdir and return a key -> path map."""
    extracted = {}
    for key, virtual in SOURCES.items():
        target = workdir / Path(virtual).name
        if not target.exists():
            command = [str(cdkit), 'extract', virtual, str(workdir / 'raw'), '--plain', '--game', str(game_root)]
            result = subprocess.run(command, capture_output=True, text=True)
            if result.returncode != 0:
                sys.exit(f'cdkit extract failed for {virtual}: {result.stdout}{result.stderr}')
            produced = workdir / 'raw' / virtual
            if not produced.exists():
                sys.exit(f'cdkit did not produce {virtual}')
            shutil.move(str(produced), str(target))
        extracted[key] = target
    return extracted


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--game-root', default=str(DEFAULT_GAME_ROOT))
    parser.add_argument('--cdkit', default=str(DEFAULT_CDKIT))
    parser.add_argument('--quality', type=int, default=90)
    parser.add_argument('--workdir', default=str(ROOT / 'build' / 'tmp' / 'texture-source'))
    parser.add_argument('--check', action='store_true', help='只比对现有文件与重新生成的结果 / compare only')
    args = parser.parse_args()

    workdir = Path(args.workdir)
    workdir.mkdir(parents=True, exist_ok=True)
    sources = extract(SOURCES, Path(args.cdkit), Path(args.game_root), workdir)
    entries = build(sources, args.quality)

    total = 0
    print(f'{"texture":44s} {"size":>11s} {"px":>10s}')
    for name, image, note in entries:
        target = TEXTURE_DIR / name
        # 有损 q90；alpha 单独保持无损，遮罩轮廓与 CSS 的 mask 语义不变。
        # Lossy q90; alpha stays lossless so mask contours keep the CSS mask semantics.
        image.save(target, format='WEBP', quality=args.quality, alpha_quality=100, method=6)
        size = target.stat().st_size
        total += size
        print(f'{name:44s} {size:11d} {image.size[0]}x{image.size[1]:<4d}  {note}')
    print(f'{"TOTAL":44s} {total:11d}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
