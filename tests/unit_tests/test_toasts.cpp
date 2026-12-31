#include "crimson_mod_menu.hpp"
#include "core/cmm_config.h"
#include "mod_discovery/cmm_registry.h"
#include "overlay/cmm_font_loader.h"
#include "overlay/cmm_overlay_input.h"
#include "overlay/ui/cmm_ui_controller.h"
#include "overlay/ui/cmm_ui_toast_tracks.h"
#include "test_gfx_record.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace {
#define TOAST_CHECK(condition) do { if (!(condition)) { std::fprintf(stderr,"Toast check failed at %d: %s\n",__LINE__,#condition); return 1; } } while (false)

CrimsonModRegistration Registration(const char* id) {
    CrimsonModRegistration value{};
    value.abi_version=CRIMSON_MOD_SETTINGS_ABI_VERSION;
    value.struct_size=sizeof(value);
    value.mod_id=id;
    value.fallback_name="Toast integration test";
    return value;
}

int TestToastRequests() {
    auto& registry=cmm::ModRegistry::Instance();
    registry.Clear();
    const bool enabledBefore=cmm::HostConfigStore::Instance().GetSnapshot().toasts_enabled;
    cmm::HostConfigStore::Instance().UpdateToastsEnabled(true);
    struct Cleanup {
        bool enabled;
        ~Cleanup() { cmm::ModRegistry::Instance().Clear(); cmm::HostConfigStore::Instance().UpdateToastsEnabled(enabled); }
    } cleanup{enabledBefore};
    CrimsonModMenuApiV1 api{};
    TOAST_CHECK(CrimsonModMenu_GetApi(1,&api,sizeof(api)) && api.show_toast && api.cancel_toast);
    auto toast=CrimsonToastDefaults();
    TOAST_CHECK(toast.fade_in_ms==500 && toast.fade_out_ms==500 && toast.duration_ms==3000);
    toast.message="Settings saved";
    TOAST_CHECK(!api.show_toast("toast_test",&toast));
    auto reg=Registration("toast_test");
    TOAST_CHECK(api.register_mod(&reg));
    TOAST_CHECK(!api.show_toast(nullptr,&toast) && !api.show_toast(reg.mod_id,nullptr));
    const auto reject=[&](CrimsonToast value) { return !api.show_toast(reg.mod_id,&value); };
    auto invalid=toast; invalid.struct_size--;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.reserved=1;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.style=CRIMSON_TOAST_EVENT+1;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.duration_ms=0;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.duration_ms=60001;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.fade_in_ms=60001;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.fade_out_ms=60001;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.message=nullptr;
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.message="";
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.message="\xc3\x28";
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.message="Line\nBreak";
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.title="Short style rejects titles";
    TOAST_CHECK(reject(invalid));
    std::string tooLong(CRIMSON_TOAST_MAX_TEXT_BYTES+1,'x');
    invalid=toast; invalid.message=tooLong.c_str();
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.style=CRIMSON_TOAST_PANEL; invalid.title="Bad\nTitle";
    TOAST_CHECK(reject(invalid));
    std::string longTitle(CRIMSON_TOAST_MAX_TITLE_BYTES+1,'y');
    invalid.title=longTitle.c_str();
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.message="Invalid\x01";
    TOAST_CHECK(reject(invalid));
    TOAST_CHECK(!registry.HasToastWork());

    // 输入字符串和时长在返回前复制，排队期间不消耗下一条通知的可见时间。
    // Copy strings and durations before returning, without spending the next notification's visible time while queued.
    std::string body="Saved in memory", title="Configuration";
    toast.style=CRIMSON_TOAST_PANEL; toast.message=body.c_str(); toast.title=title.c_str();
    const auto first=api.show_toast(reg.mod_id,&toast);
    TOAST_CHECK(first);
    body.assign("Modified by caller"); title.clear(); toast.duration_ms=1;
    auto frame=registry.GetToastFrame(10000);
    TOAST_CHECK(frame.request && frame.request->handle==first && frame.elapsed_ms==0);
    TOAST_CHECK(frame.request->message=="Saved in memory" && frame.request->title=="Configuration" && frame.request->duration_ms==3000);
    toast=CrimsonToastDefaults(); toast.message="Next";
    const auto second=api.show_toast(reg.mod_id,&toast);
    TOAST_CHECK(second && second!=first);
    // 覆盖模式：新通知立即取消并替换上一条通知。
    // Overwrite mode: a newer notification immediately cancels and replaces the prior one.
    TOAST_CHECK(frame.request->cancelled.load());
    frame=registry.GetToastFrame(10050);
    TOAST_CHECK(frame.request && frame.request->handle==second && frame.elapsed_ms==0);
    TOAST_CHECK(!api.cancel_toast("another_mod",second) && !api.cancel_toast(nullptr,second));
    TOAST_CHECK(api.cancel_toast(reg.mod_id,second) && frame.request->cancelled.load());
    TOAST_CHECK(!registry.HasToastWork() && !api.cancel_toast(reg.mod_id,second));

    // 关闭动画可以分别设为零，停留时间仍然完整保留。
    // Either animation can be zero while retaining the complete hold duration.
    toast.fade_in_ms=toast.fade_out_ms=0; toast.duration_ms=1;
    TOAST_CHECK(api.show_toast(reg.mod_id,&toast));
    TOAST_CHECK(registry.GetToastFrame(20000).request && !registry.GetToastFrame(20001).request);
    toast.duration_ms=60000;
    TOAST_CHECK(api.show_toast(reg.mod_id,&toast));
    auto previousGeneration=registry.GetToastFrame(21000).request;
    TOAST_CHECK(previousGeneration && api.register_mod(&reg));
    TOAST_CHECK(previousGeneration->cancelled.load() && !registry.HasToastWork());

    // 覆盖模式下后提交的通知立即取代旧通知，更新替换当前通知并重新计时，旧快照立即失效。
    // In overwrite mode a newer submission replaces the previous one immediately; updating replaces the active copy and restarts timing while invalidating old snapshots.
    toast=CrimsonToastDefaults(); toast.message="Loading";
    const auto replaced=api.show_toast(reg.mod_id,&toast);
    const auto updating=api.show_toast(reg.mod_id,&toast);
    TOAST_CHECK(replaced && updating && !api.cancel_toast(reg.mod_id,replaced));
    auto beforeUpdate=registry.GetToastFrame(21010).request;
    toast.message="Complete";
    TOAST_CHECK(!api.update_toast("foreign",updating,&toast));
    TOAST_CHECK(!api.update_toast(reg.mod_id,updating,nullptr));
    TOAST_CHECK(api.update_toast(reg.mod_id,updating,&toast));
    TOAST_CHECK(beforeUpdate->cancelled.load());
    frame=registry.GetToastFrame(21510);
    TOAST_CHECK(frame.request->handle==updating && frame.request->message=="Complete" && frame.elapsed_ms==0);

    // 已显示通知冻结当前阶段并淡出，重复关闭不会重新开始倒计时。
    // Dismissing a visible notification freezes its phase and fades, with repeated dismissal retaining the same deadline.
    TOAST_CHECK(!api.dismiss_toast("foreign",updating));
    TOAST_CHECK(registry.GetToastFrame(22010).elapsed_ms==500);
    TOAST_CHECK(api.dismiss_toast(reg.mod_id,updating));
    frame=registry.GetToastFrame(22010);
    TOAST_CHECK(frame.request && frame.elapsed_ms==500 && frame.dismissal_opacity==1);
    TOAST_CHECK(!api.update_toast(reg.mod_id,updating,&toast));
    TOAST_CHECK(api.dismiss_toast(reg.mod_id,updating));
    frame=registry.GetToastFrame(22260);
    TOAST_CHECK(frame.request && frame.elapsed_ms==500 && frame.dismissal_opacity>0 && frame.dismissal_opacity<1);
    TOAST_CHECK(!registry.GetToastFrame(22510).request && !registry.HasToastWork());
    toast.fade_out_ms=0;
    const auto instantDismiss=api.show_toast(reg.mod_id,&toast);
    TOAST_CHECK(registry.GetToastFrame(22600).request && api.dismiss_toast(reg.mod_id,instantDismiss));
    TOAST_CHECK(!registry.GetToastFrame(22600).request);

    // 全局关闭立即清理当前与待显示通知，关闭期间拒绝提交与更新，重新开启不恢复旧通知。
    // Globally disabling clears visible and queued notifications, rejects submissions and updates, and enabling never restores old requests.
    toast=CrimsonToastDefaults(); toast.message="Disabled notification";
    const auto disabled=api.show_toast(reg.mod_id,&toast);
    auto disabledSnapshot=registry.GetToastFrame(22700).request;
    cmm::HostConfigStore::Instance().UpdateToastsEnabled(false);
    TOAST_CHECK(disabledSnapshot && disabledSnapshot->cancelled.load() && !registry.HasToastWork());
    TOAST_CHECK(!api.show_toast(reg.mod_id,&toast) && !api.update_toast(reg.mod_id,disabled,&toast));
    cmm::HostConfigStore::Instance().UpdateToastsEnabled(true);
    TOAST_CHECK(!registry.HasToastWork());

    // 并发覆盖提交产生全局唯一非零句柄，只保留最新一条；注销后不残留请求。
    // Concurrent overwriting submissions produce globally unique nonzero handles with only the latest kept, leaving no requests after unregistering.
    std::vector<CrimsonToastHandle> accepted;
    std::mutex acceptedMutex;
    std::array<std::jthread,4> workers;
    for (auto& worker : workers) worker=std::jthread([&] {
        for (int i=0;i<16;++i) if (const auto handle=api.show_toast(reg.mod_id,&toast)) {
            std::lock_guard lock(acceptedMutex);
            accepted.push_back(handle);
        }
    });
    for (auto& worker : workers) worker.join();
    TOAST_CHECK(accepted.size()==64);
    TOAST_CHECK(std::set<CrimsonToastHandle>(accepted.begin(),accepted.end()).size()==accepted.size());
    auto outstanding=registry.GetToastFrame(22000).request;
    TOAST_CHECK(outstanding && api.unregister_mod(reg.mod_id));
    TOAST_CHECK(outstanding->cancelled.load() && !registry.HasToastWork() && !api.show_toast(reg.mod_id,&toast));

    // 多模组提交时后提交者同样直接覆盖当前通知。
    // Submissions across multiple mods likewise overwrite the active toast immediately.
    std::array<const char*,5> ids{"toast_0","toast_1","toast_2","toast_3","toast_4"};
    CrimsonToastHandle latest=0;
    for (size_t i=0;i<ids.size();++i) {
        auto registration=Registration(ids[i]);
        TOAST_CHECK(api.register_mod(&registration));
        latest=api.show_toast(ids[i],&toast);
        TOAST_CHECK(latest);
    }
    TOAST_CHECK(registry.GetToastFrame(22500).request->handle==latest);
    TOAST_CHECK(api.cancel_toast(ids.back(),latest) && !registry.HasToastWork());
    registry.Clear();

    // 退出与提交竞争时，注册表锁保证注销完成后不存在旧代 Toast。
    // When removal races submission, the registry lock prevents old-generation Toasts from surviving unregister.
    TOAST_CHECK(api.register_mod(&reg));
    std::atomic<bool> started=false;
    std::jthread producer([&](std::stop_token token) {
        started.store(true,std::memory_order_release);
        while (!token.stop_requested()) api.show_toast(reg.mod_id,&toast);
    });
    while (!started.load(std::memory_order_acquire)) std::this_thread::yield();
    TOAST_CHECK(api.unregister_mod(reg.mod_id));
    producer.request_stop(); producer.join();
    TOAST_CHECK(!registry.HasToastWork());

    // 预设关键帧的时间边界来自解码后的游戏序列，按调用方指定的三个阶段重定时。
    // Preset time boundaries come from decoded game sequences and are retimed to the caller's three phases.
    using namespace cmm::ui::toast;
    TOAST_CHECK(PhaseTime(0,500,3000,500,3540,9600,10860)==0);
    TOAST_CHECK(PhaseTime(500,500,3000,500,3540,9600,10860)==3540);
    TOAST_CHECK(PhaseTime(3500,500,3000,500,3540,9600,10860)==9600);
    TOAST_CHECK(PhaseTime(4000,500,3000,500,3540,9600,10860)==10860);
    TOAST_CHECK(PhaseTime(0,0,1,0,3540,9600,10860)==3540);
    TOAST_CHECK(PhaseTime(1,0,1,0,3540,9600,10860)==10860);
    TOAST_CHECK(Sample(ShortText,0)==0 && Sample(ShortText,3540)==1 && Sample(ShortText,10860)==0);
    TOAST_CHECK(Sample(PanelTextX,2116)<-55 && Sample(PanelTextX,3599)>6 && Sample(PanelTextX,5156)==-1);
    TOAST_CHECK(Sample(PanelTitleY,5460)==0 && Sample(PanelBg,17040)==0);
    std::printf("[PASS] Toast requests, lifetime, limits and timing\n");
    return 0;
}

int TestToastRendering() {
    using namespace cmm;
    auto& registry=ModRegistry::Instance();
    registry.Clear();
    const bool enabledBefore=HostConfigStore::Instance().GetSnapshot().toasts_enabled;
    HostConfigStore::Instance().UpdateToastsEnabled(true);
    struct Cleanup {
        bool enabled;
        ~Cleanup() { ModRegistry::Instance().Clear(); OverlayInput::Instance().Reset(); HostConfigStore::Instance().UpdateToastsEnabled(enabled); }
    } cleanup{enabledBefore};
    CrimsonModMenuApiV1 api{};
    TOAST_CHECK(CrimsonModMenu_GetApi(1,&api,sizeof(api)));
    auto registration=Registration("toast_render");
    TOAST_CHECK(api.register_mod(&registration));
    TOAST_CHECK(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)));
    struct ComScope { ~ComScope() { CoUninitialize(); } } comScope;
    constexpr UINT width=1920,height=1080;
    // 绘制目标把通知折算成 GPU 实例，覆盖率改由实例边界与颜色计算。
    // The drawing target folds the toast into GPU instances, so coverage is computed from instance bounds and colours.
    test::GfxRecord record;
    record.Attach(width,height);
    auto& surface=record.surface;
    ui::UiController controller;
    TOAST_CHECK(controller.Initialize(&surface,GetModuleHandleW(nullptr)));
    TOAST_CHECK(FontLoader::Instance().IsReady());
    auto& input=OverlayInput::Instance();
    input.Reset(); input.SetMenuOpen(false);
    auto toast=CrimsonToastDefaults();
    const auto render=[&](uint64_t now) {
        record.Begin();
        surface.SetTransform(rendering::Matrix{});
        surface.Clear({0,0,0,0});
        controller.RenderToasts(&surface, cmm::ui::ComputeViewportMetrics(float(width), float(height)),"zho-cn",now);
        return record.batch.AcceptedAll() && !input.IsMenuOpen();
    };
    // 覆盖率：各实例边界面积按颜色 alpha 加权，与旧的像素 alpha 总和同义，动画过程中单调变化。
    // Coverage weights each instance's bounds area by its colour alpha, matching the old pixel alpha sum.
    const auto coverage=[&] {
        double sum=0;
        for (const auto& quad : record.Instances())
            sum+=double(quad.color[3])*std::max(0.0,double(quad.bounds[2]-quad.bounds[0]))*
                std::max(0.0,double(quad.bounds[3]-quad.bounds[1]));
        return sum;
    };
    // 可见区域判定：实例边界与裁剪区的交集必须落在预期区域内，等价于旧的区域外像素全透明。
    // Visible-area check: the intersection of instance bounds with the clip must stay inside the expected
    // region, the equivalent of "no visible pixel outside the region".
    const auto allInside=[&](float left,float top,float right,float bottom) {
        for (const auto& quad : record.Instances()) {
            const float l=std::max(quad.bounds[0],quad.clip[0]), t=std::max(quad.bounds[1],quad.clip[1]);
            const float r=std::min(quad.bounds[2],quad.clip[2]), b=std::min(quad.bounds[3],quad.clip[3]);
            if (r<=l || b<=t) continue;
            if (l<left-.01f || t<top-.01f || r>right+.01f || b>bottom+.01f) return false;
        }
        return true;
    };
    // 旧断言是整帧 alpha 字节和 >100000（每像素 0..255，在 Direct2D 位图上逐像素求和）；记录制 coverage
    // 以 0..1 的实例 alpha 加权实例边界面积，数值约差 255 倍，因此等价阈值是 100000/255。
    // 区域保证仍由 allInside 承担（旧 allOutsideClear：区域外不允许有墨迹）。
    // The former assertion was a whole-frame alpha-byte sum > 100000 (0..255 per pixel, summed over the D2D
    // bitmap); the recorded coverage weights instance bounds area by 0..1 instance alpha, differing by a
    // factor of about 255, so the equivalent threshold is 100000/255. The regional guarantee stays with
    // allInside (the former allOutsideClear: no ink outside the region).
    const auto visible=[&] {
        return coverage()>100000.0/255.0;
    };

    // 同一实际渲染入口在菜单关闭时绘制，动画结束后清空且不改变输入状态。
    // The real rendering entry draws with the menu closed, clears after exit and leaves input state unchanged.
    toast.message="预设已保存";
    TOAST_CHECK(api.show_toast(registration.mod_id,&toast));
    TOAST_CHECK(render(10000) && coverage()==0);
    TOAST_CHECK(render(10125));
    TOAST_CHECK(render(10250));
    TOAST_CHECK(render(10500) && visible());
    TOAST_CHECK(allInside(400,200,1520,270));
    const auto shortFull=coverage();
    TOAST_CHECK(render(13500));
    TOAST_CHECK(render(13750) && coverage()<shortFull);
    TOAST_CHECK(render(14000) && coverage()==0 && !registry.HasToastWork());

    toast.style=CRIMSON_TOAST_PANEL;
    toast.title="模组通知";
    toast.message="预设已应用\n修改将在返回游戏后生效。";
    TOAST_CHECK(api.show_toast(registration.mod_id,&toast));
    TOAST_CHECK(render(20000) && coverage()==0);
    TOAST_CHECK(render(20125));
    TOAST_CHECK(render(20250));
    const bool panelRendered = render(20500);
    if (!panelRendered || !visible()) {
        // 打印面板 toast 在 20500 时刻的实际记录，区分渲染失败、几何变化与可见性判定变化。
        // Print the panel toast's actual records at t=20500 to separate a render failure from a geometry change
        // and a visibility-check change, without a rebuild.
        std::printf("[TOAST] t=20500 rendered=%d instances=%zu visible=%d coverage=%g\n",
                    panelRendered ? 1 : 0, record.Instances().size(), visible() ? 1 : 0, coverage());
        for (const auto& instance : record.Instances())
            std::printf("[TOAST]   kind=%g bounds=%g,%g,%g,%g color3=%g\n", instance.params[0],
                        instance.bounds[0], instance.bounds[1], instance.bounds[2], instance.bounds[3],
                        instance.color[3]);
    }
    TOAST_CHECK(panelRendered && visible());
    TOAST_CHECK(allInside(0,170,900,400));
    const auto panelFull=coverage();
    TOAST_CHECK(render(23500));
    TOAST_CHECK(render(23750) && coverage()<=panelFull);
    TOAST_CHECK(render(24000) && coverage()==0);

    // 提前关闭的录制内容逐步消失；冻结阶段后不再跳到原生退场起点。
    // Early dismissal progressively removes the recorded content without jumping from the frozen phase to the native exit start.
    const auto dismissed=api.show_toast(registration.mod_id,&toast);
    TOAST_CHECK(render(25000) && render(25500));
    const auto beforeDismiss=coverage();
    TOAST_CHECK(api.dismiss_toast(registration.mod_id,dismissed));
    TOAST_CHECK(render(25500) && coverage()==beforeDismiss);
    TOAST_CHECK(render(25750) && coverage()>0 && coverage()<beforeDismiss);
    TOAST_CHECK(render(26000) && coverage()==0);

    // 两端动画都关闭后，首帧立即可见；卸载在下次帧中清除，存活的副本不再绘制。
    // With both transitions disabled, the first frame is immediately visible; unregister removes it on the next frame even if a snapshot survives.
    toast.fade_in_ms=toast.fade_out_ms=0;
    TOAST_CHECK(api.show_toast(registration.mod_id,&toast));
    TOAST_CHECK(render(30000) && visible());
    auto snapshot=registry.GetToastFrame(30000).request;
    TOAST_CHECK(api.unregister_mod(registration.mod_id) && snapshot->cancelled.load());
    TOAST_CHECK(render(30001) && coverage()==0 && !input.IsMenuOpen());
    std::printf("[PASS] Toast rendering with closed menu and native assets\n");
    return 0;
}

int TestToastExtendedFields() {
    auto& registry=cmm::ModRegistry::Instance();
    registry.Clear();
    const bool enabledBefore=cmm::HostConfigStore::Instance().GetSnapshot().toasts_enabled;
    cmm::HostConfigStore::Instance().UpdateToastsEnabled(true);
    struct Cleanup {
        bool enabled;
        ~Cleanup() { cmm::ModRegistry::Instance().Clear(); cmm::HostConfigStore::Instance().UpdateToastsEnabled(enabled); }
    } cleanup{enabledBefore};
    // 可选副标题按 struct_size 判定；旧版 40 字节结构与扩展结构都要可用。
    // The optional subtitle is gated by struct_size; both the previous 40-byte structure and the extended one stay valid.
    TOAST_CHECK(sizeof(CrimsonToast)==48);
    TOAST_CHECK(CRIMSON_TOAST_BYTES_V1==offsetof(CrimsonToast,subtitle));
    auto reg=Registration("toast_extended");
    TOAST_CHECK(cmm::ModRegistry::Instance().RegisterMod(&reg));
    auto toast=CrimsonToastDefaults();
    toast.style=CRIMSON_TOAST_EVENT;
    toast.title="Event title";
    toast.subtitle="Event subtitle";
    toast.message="Event body";
    const auto handle=cmm::ModRegistry::Instance().ShowToast("toast_extended",&toast);
    TOAST_CHECK(handle);
    auto frame=registry.GetToastFrame(0);
    TOAST_CHECK(frame.request && frame.request->title=="Event title" && frame.request->subtitle=="Event subtitle");
    TOAST_CHECK(frame.request->style==CRIMSON_TOAST_EVENT);
    TOAST_CHECK(registry.CancelToast("toast_extended",handle));

    // 旧版结构只声明 40 字节，副标题按无副标题处理。
    // The previous structure declares 40 bytes, so the subtitle is treated as absent.
    CrimsonToast legacy=toast;
    legacy.struct_size=CRIMSON_TOAST_BYTES_V1;
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    auto* pages = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 2 * system.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    TOAST_CHECK(pages);
    struct FreePages { void* pages; ~FreePages() { VirtualFree(pages, 0, MEM_RELEASE); } } freePages{pages};
    DWORD oldProtection = 0;
    TOAST_CHECK(VirtualProtect(pages + system.dwPageSize, system.dwPageSize, PAGE_NOACCESS, &oldProtection));
    auto* shortToast = reinterpret_cast<CrimsonToast*>(pages + system.dwPageSize - CRIMSON_TOAST_BYTES_V1);
    std::memcpy(shortToast, &legacy, CRIMSON_TOAST_BYTES_V1);
    // 真实旧结构紧邻不可读页，不能读取新版尾字段。
    // A real legacy-sized object borders an inaccessible page, preventing reads of newer trailing fields.
    const auto legacyHandle=cmm::ModRegistry::Instance().ShowToast("toast_extended",shortToast);
    TOAST_CHECK(legacyHandle);
    const auto legacyFrame=registry.GetToastFrame(0);
    TOAST_CHECK(legacyFrame.request && legacyFrame.request->handle==legacyHandle);
    TOAST_CHECK(legacyFrame.request->subtitle.empty());
    TOAST_CHECK(registry.CancelToast("toast_extended",legacyHandle));

    // 标题可选：只带副标题与正文的事件通知同样通过校验。
    // The title is optional: an event notification with only a subtitle and a body also passes validation.
    auto untitled=toast; untitled.title=nullptr;
    const auto untitledHandle=cmm::ModRegistry::Instance().ShowToast("toast_extended",&untitled);
    TOAST_CHECK(untitledHandle);
    const auto untitledFrame=registry.GetToastFrame(0);
    TOAST_CHECK(untitledFrame.request && untitledFrame.request->title.empty() &&
        untitledFrame.request->subtitle=="Event subtitle" && untitledFrame.request->message=="Event body");
    TOAST_CHECK(registry.CancelToast("toast_extended",untitledHandle));

    // 副标题换行、超长与 SHORT 带副标题都要拒绝。
    // A newline, an oversized subtitle and a SHORT style carrying a subtitle are rejected.
    const auto reject=[&](CrimsonToast value) { return !cmm::ModRegistry::Instance().ShowToast("toast_extended",&value); };
    auto invalid=toast; invalid.subtitle="Bad\nSubtitle";
    TOAST_CHECK(reject(invalid));
    std::string longSubtitle(CRIMSON_TOAST_MAX_SUBTITLE_BYTES+1,'z');
    invalid=toast; invalid.subtitle=longSubtitle.c_str();
    TOAST_CHECK(reject(invalid));
    invalid=toast; invalid.style=CRIMSON_TOAST_SHORT;
    TOAST_CHECK(reject(invalid));
    std::printf("[PASS] Toast extended fields\n");
    return 0;
}

int TestToastInkCoverage() {
    // 水墨扩散参数来自 uimaterialparameters.xml:35-56；覆盖率随进度单调上升，边缘噪声只扰动过渡带。
    // Ink spread parameters come from uimaterialparameters.xml:35-56; coverage rises with progress while noise only perturbs the transition band.
    const auto covered=[&](float progress) { return cmm::ui::toast::InkCoverage(0.5f,0.5f,progress,cmm::ui::toast::EventInkParams(progress),0.5f); };
    TOAST_CHECK(covered(0.0f)==0.0f);
    TOAST_CHECK(covered(1.0f)==1.0f);
    // 覆盖率在平滑面积带宽内从 0 升到 1，之后保持完全展开。
    // Coverage rises from 0 to 1 inside the smoothness band and stays fully open afterwards.
    TOAST_CHECK(covered(0.10f)<covered(0.25f) && covered(0.25f)<covered(0.50f));
    TOAST_CHECK(covered(0.50f)==1.0f && covered(0.75f)==1.0f);
    auto params=cmm::ui::toast::EventInkParams(0.5f);
    TOAST_CHECK(params.spreadProgress==0.5f && params.centerRatio==2.5f && params.noiseIntensity==0.2f && params.smoothnessArea==0.5f);
    // 同一进度下，远离中心的点覆盖率低于中心。
    // At the same progress a point away from the center covers less than the center.
    TOAST_CHECK(cmm::ui::toast::InkCoverage(1.0f,1.0f,0.5f,params,0.5f)<cmm::ui::toast::InkCoverage(0.5f,0.5f,0.5f,params,0.5f));
    std::printf("[PASS] Toast ink spread coverage\n");
    return 0;
}

#undef TOAST_CHECK
}

int TestToasts() {
    if (TestToastRequests()!=0) return 1;
    if (TestToastExtendedFields()!=0) return 1;
    if (TestToastInkCoverage()!=0) return 1;
    return TestToastRendering();
}
