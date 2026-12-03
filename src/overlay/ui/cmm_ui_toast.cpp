#include "cmm_ui_controller.h"
#include "cmm_ui_toast_tracks.h"
#include "cmm_ui_native_opacity.h"
#include "overlay/cmm_font_loader.h"
#include "overlay/cmm_overlay_assets.h"

namespace cmm::ui {
void UiController::RenderToasts(ID2D1RenderTarget* dc, float width, float height,
                              const std::string& language, uint64_t now) {
    if (!dc || width<=0 || height<=0) return;
    (void)FontLoader::Instance().IsReady();
    m_theme.EnsureResources(dc,m_dwriteFactory,m_selfModule,language);
    if (!m_theme.FormatToastShort() || !m_theme.FormatToastPanel() || !m_theme.FormatToastTitle() ||
        !m_theme.FormatToastEventTitle() || !m_theme.FormatToastEventBody()) return;
    const auto frame=ModRegistry::Instance().GetToastFrame(now);
    if (!frame.request || frame.request->cancelled.load(std::memory_order_acquire)) return;
    const auto& request=*frame.request;
    // 模组提前关闭时冻结当前原生阶段，并按其配置时长淡出；这是扩展中断规则，不是游戏序列轨道。
    // Early mod dismissal freezes the native phase and fades for the configured duration; this is an extension interruption rule, not a game sequence track.
    const float dismissal=frame.dismissal_opacity;
    const bool panel=request.style==CRIMSON_TOAST_PANEL;
    const bool event=request.style==CRIMSON_TOAST_EVENT;
    const float time=toast::PhaseTime(frame.elapsed_ms,request.fade_in_ms,request.duration_ms,request.fade_out_ms,
                                     event ? toast::EventPhaseInEnd : panel ? 5460.0f : 3540.0f,
                                     event ? toast::EventPhaseHoldEnd : panel ? 15420.0f : 9600.0f,
                                     event ? toast::EventPhaseEnd : panel ? 17040.0f : 10860.0f);
    // [GameHTML] alertsystemoverview.html:26,29；[GameCSS] gamecommon.css:138,140,143：全视口缩放容器及左上、居中顶端原点。
    // [GameHTML] alertsystemoverview.html:26,29; [GameCSS] gamecommon.css:138,140,143: full-viewport scale containers and top-left and top-center origins.
    // 模组通知复用宿主现有视口比例；游戏 cpp-ui-hud-scale-layer 的用户缩放值未在此读取。
    // Mod notifications reuse the host viewport scale; the game's cpp-ui-hud-scale-layer user scale is not read here.
    const auto vp=ComputeViewportMetrics(width,height);
    D2D1_MATRIX_3X2_F saved;
    dc->GetTransform(&saved);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(vp.scale,vp.scale)*D2D1::Matrix3x2F::Translation(vp.originX,vp.originY));
    auto& assets=OverlayAssets::Instance();
    const auto message=Utf8ToWide(request.message);
    const auto title=Utf8ToWide(request.title);
    const auto text=[&](const std::wstring& value,IDWriteTextFormat* format,const D2D1_RECT_F& bounds,float alpha,
                        ID2D1SolidColorBrush* brush) {
        if (alpha<=0 || value.empty() || !brush) return;
        // [GameSeq] toastmessageview.paseq.json:184 与 cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4561：opacity 同时作用于正文、阴影和描边。
        // [GameSeq] toastmessageview.paseq.json:184 and cd_ui_hud_questmessage_knowledge_complete2.paseq.json:4561: opacity affects fill, shadow and stroke together.
        // 仅独立 Toast 动画使用透明度层，设置列表逐行绘制不使用此路径。
        // Only standalone Toast animation uses opacity layers; settings-row rendering never takes this path.
        dc->PushAxisAlignedClip(bounds,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (alpha<1) dc->PushLayer(D2D1::LayerParameters(bounds,nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::Matrix3x2F::Identity(),alpha),nullptr);
        m_theme.DrawTextStroked(dc,value,format,bounds,brush,false,1);
        if (alpha<1) dc->PopLayer();
        dc->PopAxisAlignedClip();
    };
    if (event) {
        // [GameCSS] alertsystemview.css:19 .main-chapter-message-complete-2：top:180、left:50、width:450。
        // [GameCSS] alertsystemview.css:19 .main-chapter-message-complete-2: top:180, left:50 and width:450.
        const float rootLeft=50,rootTop=180;
        // 底板按已解析的水墨扩散参数逐层展开；像素级 HLSL 未复刻，覆盖率只决定图层透明度。
        // The backdrop unfolds per layer from the parsed ink spread parameters; pixel level HLSL is not reproduced, coverage only sets layer opacity.
        const float progress=std::clamp(time/toast::EventPhaseInEnd,0.0f,1.0f);
        const auto ink=toast::EventInkParams(progress);
        const float cover=toast::InkCoverage(1.0f,1.0f,ink.spreadProgress,ink,0.5f);
        // [GameCSS] alertsystemview.css:41 .stage-alert-bg-gradation：circle_half 450x130、left:-50、top:-15、multiply #000000、opacity .4。
        // [GameCSS] alertsystemview.css:41 .stage-alert-bg-gradation: circle_half 450x130 at left:-50 and top:-15, multiply #000000 and opacity .4.
        // 水墨覆盖率作用在这层底板上，底板随扩散进度展开。
        // The ink coverage drives this backdrop layer, which unfolds with the spread progress.
        assets.DrawNativeGlow(dc,OverlayAssets::NativeGlow::EventGradation,
            D2D1::RectF(rootLeft-50,rootTop-15,rootLeft+400,rootTop+115),toast::Sample(toast::EventGradation,time)*cover*dismissal);
        // 图标列取消：Toast 不提供图标支持，文字改用腾出的整行宽度，左右各留 12 的内边距。
        // The icon column is gone: Toasts offer no icon support, so the text takes the freed width with a 12 px inset on both sides.
        // [GameCSS] alertsystemview.css:47 .stage-alert-text-wrap 的原生 padding-left:102 为图标列预留，这里不再占用。
        // [GameCSS] alertsystemview.css:47 reserves padding-left:102 for the icon column; the freed space is no longer reserved.
        const float textLeft=rootLeft+12;
        const float textWidth=std::clamp(vp.viewW-rootLeft-24,150.0f,426.0f);
        const float textX=textLeft+toast::Sample(toast::EventTitleX,time);
        const float titleTop=rootTop+11;
        // [GameCSS] cdcommon_font.css:12 .font-text-main-yellow：标题 24px、#ffd292、阴影 #181818。
        // [GameCSS] cdcommon_font.css:12 .font-text-main-yellow: 24px title in #ffd292 with an #181818 shadow.
        // 标题可选：为空时不占 25px 行高，正文与副标题直接上移。
        // The title is optional: when empty it reserves no 25 px line, so the subtitle and body move up.
        float textTop=titleTop;
        if (!title.empty()) {
            const D2D1_COLOR_F titleColor = D2D1::ColorF(0xff/255.0f,0xd2/255.0f,0x92/255.0f,1);
            text(title,m_theme.FormatToastEventTitle(),D2D1::RectF(textX,titleTop,textX+textWidth,titleTop+25),
                 toast::Sample(toast::EventTitleOpacity,time)*dismissal,m_theme.BrushByColor(titleColor));
            textTop=titleTop+25;
        }
        // 副标题紧跟在主标题下方，正文再往下；游戏原生事件通知只有标题与正文，副标题属于扩展行。
        // The subtitle sits directly under the main title and the body follows it; the native event notification has only a title and a body, so the subtitle is an extension row.
        const auto subtitle=Utf8ToWide(request.subtitle);
        if (!subtitle.empty()) {
            text(subtitle,m_theme.FormatToastEventBody(),D2D1::RectF(textX,textTop,textX+textWidth,textTop+21),
                 toast::Sample(toast::EventTitleOpacity,time)*dismissal*.85f,m_theme.White());
            textTop+=21;
        }
        // 正文 19px、行高 21，位于副标题下方。
        // The 19px body with 21px line boxes follows the subtitle.
        const float bodyTop=textTop+toast::Sample(toast::EventTextY,time);
        float bodyHeight=21.0f;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> bodyLayout;
        bodyLayout.Attach(m_theme.AcquireTextLayout(message,m_theme.FormatToastEventBody(),textWidth,vp.viewH));
        DWRITE_TEXT_METRICS bodyMetrics{};
        if (bodyLayout && SUCCEEDED(bodyLayout->GetMetrics(&bodyMetrics)) && bodyMetrics.height>0) bodyHeight=bodyMetrics.height;
        const float textAlpha=toast::Sample(toast::EventTextOpacity,time)*dismissal;
        text(message,m_theme.FormatToastEventBody(),D2D1::RectF(textX,bodyTop,textX+textWidth,bodyTop+bodyHeight),textAlpha,m_theme.White());
        // [GameCSS] alertsystemview.css:46 .stage-alert-text-line：2px 分隔线，原生最大宽度 200 对应文字区 300。
        // [GameCSS] alertsystemview.css:46 .stage-alert-text-line: 2px rule whose authored maximum of 200 matches a 300 wide text area.
        // 文字区加宽后按同一比例放大分隔线，占满腾出的空间。
        // The rule scales by the same ratio once the text area widens, filling the freed space.
        const float lineWidth=toast::Sample(toast::EventTextLineWidth,time)*(textWidth/300.0f);
        const float lineTop=bodyTop+bodyHeight+4.0f;
        assets.DrawNativeGlow(dc,OverlayAssets::NativeGlow::EventTextLine,
            D2D1::RectF(textX,lineTop,textX+lineWidth,lineTop+2),toast::Sample(toast::EventTextLineOpacity,time)*dismissal);
    } else if (!panel) {
        // [GameCSS] alertsystemoverview_alertsystemview_shared.css:3-11：居中、top:200，正文 top:19、左右 50。
        // [GameCSS] alertsystemoverview_alertsystemview_shared.css:3-11: centered, top:200, text top:19 and horizontal padding:50.
        // [GameHTML] alertsystemoverview.html:14-16：背景额外左右 150；窄屏裁剪是扩展保护。
        // [GameHTML] alertsystemoverview.html:14-16: background adds 150 per side; narrow-screen clipping is extension protection.
        const float textWidth=std::min(vp.viewW-400,m_theme.MeasureTextWidth(message,m_theme.FormatToastShort()));
        const float bgWidth=textWidth+400, center=vp.viewW*.5f;
        const float root=toast::Sample(toast::ShortRoot,time), weight=toast::Sample(toast::ShortWeight,time);
        assets.DrawNativeGlow(dc,OverlayAssets::NativeGlow::ToastShort0,
            D2D1::RectF(center-bgWidth*.4f,214,center+bgWidth*.4f,250),
            shader::NativeTextureOpacity(root*toast::Sample(toast::ShortBg0,time),weight)*dismissal);
        assets.DrawNativeGlow(dc,OverlayAssets::NativeGlow::ToastShort1,
            D2D1::RectF(center-bgWidth*.5f,216,center+bgWidth*.5f,248),
            shader::NativeTextureOpacity(root*toast::Sample(toast::ShortBg1,time),weight)*dismissal);
        text(message,m_theme.FormatToastShort(),D2D1::RectF(center-textWidth*.5f-1,219,center+textWidth*.5f+1,260),
             root*weight*toast::Sample(toast::ShortText,time)*dismissal,m_theme.White());
    } else {
        // [GameHTML] alertsystemview.html:766-776：只复用正文标签与下方标题，省去知识图标和任务专属装饰。
        // [GameHTML] alertsystemview.html:766-776: reuse the body label and title below it, omitting knowledge icons and quest-specific decoration.
        // [GameCSS] alertsystemview.css:772,889-898：top:180+8，left:60，宽 150..800，正文左右 22/15、上下 8、23px 行高。
        // [GameCSS] alertsystemview.css:772,889-898: top:180+8, left:60, width:150..800, body insets 22/15 and 8, line height:23px.
        // 去掉图标后将文字组左移 71px 是授权扩展布局；未将省略的材质效果宣称为完整原生动画。
        // Moving the text group left by 71px after removing the icon is authorized extension layout; omitted material effects are not claimed as complete native animation.
        const float maxWidth=std::min(800.0f,vp.viewW-120);
        const float bodyWidth=std::clamp(m_theme.MeasureTextWidth(message,m_theme.FormatToastPanel())+37,150.0f,maxWidth);
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        layout.Attach(m_theme.AcquireTextLayout(message,m_theme.FormatToastPanel(),bodyWidth-37,vp.viewH-240));
        DWRITE_TEXT_METRICS metrics{};
        if (layout) layout->GetMetrics(&metrics);
        const float bodyHeight=std::clamp(metrics.height+16,39.0f,std::max(39.0f,vp.viewH-240));
        assets.DrawNativeGlow(dc,OverlayAssets::NativeGlow::ToastPanel,D2D1::RectF(60,188,60+bodyWidth,188+bodyHeight),
            shader::NativeTextureOpacity(toast::Sample(toast::PanelBg,time),.85f)*dismissal);
        const float x=toast::Sample(toast::PanelTextX,time);
        text(message,m_theme.FormatToastPanel(),D2D1::RectF(82+x,196,60+bodyWidth-15+x,188+bodyHeight),
             toast::Sample(toast::PanelText,time)*dismissal,m_theme.White());
        const auto subtitle=Utf8ToWide(request.subtitle);
        // 标题可选：为空时副标题直接接在正文标签下方，不留 23px 空行。
        // The title is optional: when empty the subtitle follows the body label without a 23 px gap.
        float subtitleY=188+bodyHeight+toast::Sample(toast::PanelTitleY,time);
        if (!title.empty()) {
            text(title,m_theme.FormatToastTitle(),D2D1::RectF(80,subtitleY,60+maxWidth-20,subtitleY+23),
                 toast::Sample(toast::PanelTitle,time)*dismissal,m_theme.Beige());
            subtitleY+=23;
        }
        // 副标题排在标题下方，与事件通知保持同一层级顺序。
        // The subtitle follows the title, matching the event notification's stacking order.
        if (!subtitle.empty())
            text(subtitle,m_theme.FormatToastPanel(),D2D1::RectF(80,subtitleY,60+maxWidth-20,subtitleY+23),
                 toast::Sample(toast::PanelTitle,time)*dismissal*.85f,m_theme.White());
    }
    dc->SetTransform(saved);
}
}
