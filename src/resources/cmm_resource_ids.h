#pragma once

// 文件用途：游戏原生 UI 材质的资源 ID 集中定义
// File purpose: centralized resource IDs for the game's native UI textures

// 游戏原生材质资源 ID（RCDATA 编号从 101 起，避开游戏自身资源段）
// Native game texture resource IDs (RCDATA numbers start at 101 to avoid the game's own resource ranges)
#define IDR_TEX_COMMON_BG_00     101 // 通用背景
                                     // common background
#define IDR_TEX_KEYGUIDE_00      102 // 按键提示图标 0
                                     // key guide icon 0
#define IDR_TEX_KEYGUIDE_01      103 // 按键提示图标 1
                                     // key guide icon 1
#define IDR_TEX_ICON_COMMON_00   104 // 通用图标
                                     // common icon
#define IDR_TEX_ITEMSLOT_00      105 // 物品槽位框
                                     // item slot frame
#define IDR_TEX_PATTERN_00       106 // 通用图案纹理
                                     // common pattern texture
#define IDR_TEX_MAINMENU_DIMMED  107 // 主菜单暗化背景
                                     // dimmed main-menu background
#define IDR_TEX_CURSOR_DEFAULT   108 // 默认鼠标光标
                                     // default mouse cursor
#define IDR_TEX_COMMON_00        109 // 通用图集 0
                                     // common texture atlas 0
#define IDR_TEX_NOISE_DARK       110 // 暗部噪点纹理
                                     // dark noise texture
#define IDR_TEX_NOISE_GAUGEBACK  111 // 仪表背噪点纹理
                                     // gauge background noise texture
#define IDR_TEX_DIAG_BAND        112 // 对角条纹带
                                     // diagonal band texture

// [GameCSS] gamecommon.css:949-960；[GameMaterial] uimaterialparameters.xml:2：原生四向材质完整噪声纹理。
// [GameCSS] gamecommon.css:949-960; [GameMaterial] uimaterialparameters.xml:2: complete native four-way material noise texture.
#define IDR_TEX_MATERIAL_NOISE_COMMON 114

// 原创功能图集；[GameCSS] settingsview.css:40-45 仅作为箭头与颜色风格参考。
// Original function atlas; [GameCSS] settingsview.css:40-45 only references arrow and color styling.
#define IDR_TEX_FUNCTION_ICONS 115
// [GameCSS] tabbar.css:80；[GameXML] cd_hud_itemquickslot_03.xml:11：独立聚焦光晕。
// [GameCSS] tabbar.css:80; [GameXML] cd_hud_itemquickslot_03.xml:11: separate focus-light texture.
#define IDR_TEX_ITEMQUICKSLOT_03 116

// [GameXML] cd_image_playguideimage.xml:283；[GameCSS] cdcommon_font.css:12、cdcommon.css:122：游戏徽记与双色黄，Ahplla 拼图遮罩。
// [GameXML] cd_image_playguideimage.xml:283; [GameCSS] cdcommon_font.css:12, cdcommon.css:122: game emblem in two yellows with Ahplla's puzzle mask.
#define IDR_TEX_ABOUT_ICON 117

// [GameXML] texture/cd_ink_bg_03.xml:2，cd_ink_bg_label_01_alpha 的无损裁剪，500×106。
// [GameXML] texture/cd_ink_bg_03.xml:2, lossless 500x106 crop of cd_ink_bg_label_01_alpha.
#define IDR_TEX_TOAST_INK_LABEL 118

// [GameXML] texture/cd_ink_bg_02.xml:2 cd_ink_tooltip_mask_04 GetRect 1,1,500,500，缩放到运行时 330px 的知识图槽。
// [GameXML] texture/cd_ink_bg_02.xml:2 cd_ink_tooltip_mask_04 GetRect 1,1,500,500, scaled to the 330px knowledge image slot.
#define IDR_TEX_KNOWLEDGE_INK_MASK 119
// [GameXML] texture/Image/Knowledgeimage/cd_knowledgeimage_character_bg.xml:2 cd_knowledgeimage_character_bg GetRect 0,0,512,512。
// [GameXML] texture/Image/Knowledgeimage/cd_knowledgeimage_character_bg.xml:2 cd_knowledgeimage_character_bg GetRect 0,0,512,512.
#define IDR_TEX_KNOWLEDGE_CHARACTER_BG 120
// [GameXML] texture/cd_tootip_decoline.xml:2 cd_tooltip_decoline_00 GetRect 1,1,664,664，缩放到运行时 318px 圆噪点。
// [GameXML] texture/cd_tootip_decoline.xml:2 cd_tooltip_decoline_00 GetRect 1,1,664,664, scaled to the 318px noise circle.
#define IDR_TEX_TOOLTIP_DECOLINE 121
// [GameCSS] templatecommon.css:1893 .quickslot-item-list-bg-8 cd_hud_itemquickslot_bg_00 900x900 铺满 650px 轮盘，并按 #333030 正片叠底烘焙。
// [GameCSS] templatecommon.css:1893 .quickslot-item-list-bg-8 cd_hud_itemquickslot_bg_00 900x900 covering the 650px wheel, baked with the #333030 multiply.
#define IDR_TEX_ITEMQUICKSLOT_WASH 122
#define IDR_TEX_KEYBOARD_ICONS 123
// [GameXML] texture/cd_uitexture_interaction_00.xml:1-6：交互气泡普通与按下态底板的整页原图。
// [GameXML] texture/cd_uitexture_interaction_00.xml:1-6: whole-page source for the normal and pressed interaction-bubble plates.
#define IDR_TEX_INTERACTION_00 124
// [GameCSS] templatecommon.css:479-492：按键提示按下白色缩放特效原图（圆形、方键、宽键、PS 触控板、肩键与扳机）。
// [GameCSS] templatecommon.css:479-492: native white-scale press-effect textures for keyguide buttons (circle, key, space, PS center, bumpers, triggers).
#define IDR_TEX_PAFX_CIRCLE_01A_KSH 125
#define IDR_TEX_PAFX_CLICK_KEY      126
#define IDR_TEX_PAFX_CLICK_SPACE    127
#define IDR_TEX_PAFX_CLICK_CENTER   128
#define IDR_TEX_PAFX_CLICK_LB       129
#define IDR_TEX_PAFX_CLICK_RB       130
#define IDR_TEX_PAFX_CLICK_LT       131
#define IDR_TEX_PAFX_CLICK_RT       132
