#include "Runtime/UI/MaterialInspector.hpp"
#include <imgui_internal.h>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#ifdef _MSC_VER
#include <crtdbg.h>
#endif

namespace {
using namespace engine;
struct Item { ImRect rect; ImGuiItemFlags flags; };
std::unordered_map<ImGuiID, Item> items;
std::unordered_map<std::string, ImGuiID> labels;
void Check(bool ok, const char* label) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", label); std::exit(1); }
}

void RunInspector() {
    auto* context = ImGui::CreateContext();
    context->TestEngineHookItems = true;
    auto& io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.DisplaySize = {1200, 2600};
    io.DeltaTime = 1.0f / 60;
    unsigned char* pixels; int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    EngineMaterial source;
    source.baseColorFactor = {.2f, .5f, .25f, .45f};
    source.metallicFactor = .16f;
    source.baseColorTexture = 0;
    source.clearcoatNormalTexture = 1;
    source.imported.sheenColor = {.6f, .2f, .3f};
    source.imported.subsurfaceFactor = .75f;
    source.imported.ior = 1.8f;
    std::optional<MaterialInstance> authored;
    const auto frame = [&] {
        items.clear();
        labels.clear();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10, 10}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({300, 2400}, ImGuiCond_Always);
        ImGui::Begin("Inspector");
        DrawMaterialInspector(source, authored);
        ImGui::End();
        ImGui::Render();
    };
    const auto find = [&](const char* name) {
        Check(labels.contains(name) && items.contains(labels.at(name)), name);
        const auto item = items.at(labels.at(name));
        Check(item.rect.Max.x <= ImGui::FindWindowByName("Inspector")->WorkRect.Max.x + 1, name);
        return item;
    };
    const auto click = [&](ImVec2 point) {
        io.AddMousePosEvent(point.x, point.y); frame(); frame();
        io.AddMouseButtonEvent(0, true); frame();
        io.AddMouseButtonEvent(0, false); frame(); frame();
    };
    const auto edit = [&](const char* name) { click(find(name).rect.GetCenter()); };
    const auto number = [&](const char* name, const char* entry) {
        const auto point = find(name).rect.GetCenter();
        io.AddMousePosEvent(point.x, point.y); frame(); frame();
        io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddMouseButtonEvent(0, true); frame();
        io.AddMouseButtonEvent(0, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); frame();
        io.AddInputCharactersUTF8(entry); frame();
        io.AddKeyEvent(ImGuiKey_Enter, true); frame();
        io.AddKeyEvent(ImGuiKey_Enter, false); frame();
    };

    frame(); frame();
    for (const char* name : {"Clear coat", "Sheen", "Anisotropy", "Diffuse transmission",
        "Parallax occlusion (POM)", "Glass / volume", "Subsurface scattering", "Iridescence"}) {
        auto id = ImGui::FindWindowByName("Inspector")->GetID(name);
        Check(items.contains(id), name);
        click(items.at(id).rect.GetCenter());
    }
    for (const auto language : {Language::English, Language::Chinese}) {
        Translator::SetLanguage(language);
        frame(); frame();
        Check(!authored, "viewing material must not create an instance");
        edit("##Coat");
        Check(authored && authored->properties.clearcoatFactor > 0 &&
            authored->properties.normalScale == 2.5f && authored->baseColorFactor == source.baseColorFactor,
            "editing clear coat should keep the legacy base");
        edit("##SheenRoughness"); edit("##Anisotropy"); edit("##DiffuseTransmission");
        number("##AnisotropyAngle", "90");
        Check(authored->properties.sheenRoughness > 0 && authored->properties.anisotropyStrength > 0 &&
            std::abs(authored->properties.anisotropyRotation - 1.5707963f) < 1e-5f &&
            authored->properties.diffuseTransmissionFactor > 0, "surface controls and angular units");
        Check(find("##ParallaxScale").flags & ImGuiItemFlags_Disabled, "missing height map allowed POM");
        edit("##HeightSource");
        Check(!context->OpenPopupStack.empty(), "height source did not open");
        edit(_SL("Base color R"));
        edit(_SL("Use extension maps"));
        Check(!authored->properties.useExtensionTextures && (find("##CoatNormal").flags & ImGuiItemFlags_Disabled),
            "disabled maps kept a normal scale control");
        edit("##ParallaxScale"); number("##ParallaxSteps", "48");
        Check(authored->properties.heightSource == 1 && authored->properties.parallaxScale > 0 &&
            authored->properties.parallaxSteps == 48, "packed height must remain available without extension maps");
        edit("##Transmission"); number("##Thickness", "0.25"); edit("##Subsurface"); edit("##Iridescence");
        number("##FilmMax", "55");
        Check(authored->properties.transmissionFactor > 0 && authored->properties.thickness == .25f &&
            authored->properties.subsurfaceFactor > 0 && authored->properties.iridescenceFactor > 0 &&
            authored->properties.iridescenceThicknessMax == 55 && authored->Valid(), "advanced optics controls");
        edit(_SL("Apply all glTF factors"));
        Check(authored == MakeMaterialInstance(source, true), "glTF action must replace all edited controls");
        edit(_SL("Restore original material"));
        Check(!authored && source.metallicFactor == .16f, "restore must remove only the instance");
        source.fromGltf = true;
        frame(); frame();
        edit("##Coat");
        Check(authored && authored->properties.sheenColor == source.imported.sheenColor &&
            authored->properties.ior == source.imported.ior, "editing glTF dropped source factors");
        edit(_SL("Apply legacy shading"));
        Check(authored == MakeMaterialInstance(source, false), "legacy preset did not restore compatibility values");
        edit(_SL("Restore original material"));
        Check(!authored && MakeMaterialInstance(source).properties == source.imported, "restore did not return to glTF");
        source.fromGltf = false;
    }
    ImGui::DestroyContext(context);
    std::puts("PASS real 300px ImGui material inspector, all 8 groups, EN/ZH, POM fallback, glTF and reset");
}
}

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* data) {
    if (id) items[id] = {data ? data->NavRect : bb, data ? data->ItemFlags : 0};
    // BeginCombo emits ItemAdd but no ItemInfo in this ImGui version.
    // Some internal items arrive before Begin has pushed the window ID.
    if (id && ctx->CurrentWindow && !ctx->CurrentWindow->IDStack.empty() &&
        id == ImHashStr("##HeightSource", 0, ctx->CurrentWindow->IDStack.back())) labels["##HeightSource"] = id;
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (label) labels[label] = id;
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }
int main() {
#ifdef _MSC_VER
    _set_error_mode(_OUT_TO_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    RunInspector();
}
