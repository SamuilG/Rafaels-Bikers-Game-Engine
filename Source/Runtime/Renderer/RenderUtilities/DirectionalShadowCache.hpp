#pragma once

namespace engine {

// The shared atlas may contain a previous pose or a portal camera. Only a
// clean static layer may be imported or copied into the persistent cache.
enum class SunDepthAction { RenderAll, Import, SaveAtlas, RenderAndSave, Restore };

struct SunDepthHistory {
    bool atlasStatic = false;
    bool stored = false;

    SunDepthAction Plan(bool matches, bool intact, bool dynamic, bool canStore) const {
        if (!matches) return SunDepthAction::RenderAll;
        if (intact && atlasStatic && !dynamic) return SunDepthAction::Import;
        if (stored) return SunDepthAction::Restore;
        // Promote only on a repeat. Continuously changing cascades pay no
        // depth copies and never allocate a second map just for one frame.
        if (dynamic && canStore)
            return intact && atlasStatic ? SunDepthAction::SaveAtlas : SunDepthAction::RenderAndSave;
        return SunDepthAction::RenderAll;
    }

    void Recorded(SunDepthAction action, bool dynamic) {
        atlasStatic = !dynamic;
        if (action != SunDepthAction::Import) stored = action != SunDepthAction::RenderAll;
    }
};

} // namespace engine
