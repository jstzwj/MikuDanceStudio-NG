#include "schedule_internal.hpp"
namespace mikudancestudio::mme {
using namespace detail;
namespace {
std::uint64_t FindEffect(const std::vector<ScheduleDescription>& effects,
                         const std::filesystem::path& path) {
    for (const auto& e : effects)
        if (PathKey(e.binding.path) == PathKey(path))
            return e.binding.id;
    return 0;
}
Assignment Value(const std::string& value, const std::vector<ScheduleDescription>& effects) {
    if (value == "none")
        return {Assignment::Kind::Host};
    if (value == "hide")
        return {Assignment::Kind::Hidden};
    if (value == "main_default")
        return {Assignment::Kind::MainDefault};
    const auto id = FindEffect(effects, std::filesystem::u8path(value));
    if (!id)
        ScheduleError("effect_not_loaded/" + value);
    return {Assignment::Kind::Effect, id};
}
}
const std::string*
MatchDefaultEffect(const std::filesystem::path& object, bool owner,
                   const std::vector<std::pair<std::string, std::string>>& defaults) {
    auto base = object.generic_u8string();
    std::replace(base.begin(), base.end(), '\\', '/');
    if (const auto slash = base.find_last_of('/'); slash != base.npos)
        base.erase(0, slash + 1);
    if (base.size() > 4096)
        ScheduleError("object_name_budget");
    for (const auto& [key, value] : defaults) {
        if (key.size() > 512)
            ScheduleError("pattern_budget");
        if (key == "self" ? owner
                          : mme_rules::WildcardMatch(base.c_str(), base.size(), key.c_str(),
                                                     key.size(), true))
            return &value;
    }
    return nullptr;
}
static bool ResolveImpl(const ScheduledObject& object, int subset, std::uint64_t scope,
                        std::uint64_t owner,
                        const std::vector<std::pair<std::string, std::string>>& defaults,
                        const AssignmentTable& table,
                        const std::vector<ScheduleDescription>& effects, Assignment& output,
                        std::string& reason, bool ignoreVisibility) try {
    Assignment next;
    bool resolved = false;
    const auto key = AssignmentKey{scope, object.id, subset},
               whole = AssignmentKey{scope, object.id, -1};
    auto shown = table.shown.find(key);
    if (shown == table.shown.end())
        shown = table.shown.find(whole);
    auto explicitValue = table.effects.find(key);
    if (explicitValue == table.effects.end())
        explicitValue = table.effects.find(whole);
    if (explicitValue != table.effects.end() &&
        explicitValue->second.kind != Assignment::Kind::Automatic) {
        next = explicitValue->second;
        resolved = true;
    }
    if (!resolved && scope) {
        const auto* value = MatchDefaultEffect(object.path, object.id == owner, defaults);
        next = value ? Value(*value, effects) : Assignment{Assignment::Kind::Host};
        resolved = true;
    }
    if (next.kind == Assignment::Kind::MainDefault) {
        if (!scope)
            ScheduleError("recursive_main_default");
        if (!ResolveImpl(object, subset, 0, 0, {}, table, effects, next, reason, true))
            return false;
        if (!ignoreVisibility && shown == table.shown.end()) {
            auto base = table.shown.find({0, object.id, subset});
            if (base == table.shown.end())
                base = table.shown.find({0, object.id, -1});
            if (base == table.shown.end() ? !object.visible : !base->second)
                next.kind = Assignment::Kind::Hidden;
        }
    }
    if (!resolved) {
        auto path = object.path;
        path.replace_extension(".fx");
        auto id = FindEffect(effects, path);
        if (!id) {
            const auto stem = object.path.stem().generic_u8string();
            const auto open = stem.find('['), close = stem.find(']', open);
            if (open != stem.npos && close != stem.npos && close > open + 1)
                id = FindEffect(effects, RelativePath(object.path.parent_path(),
                                                      stem.substr(open + 1, close - open - 1)));
        }
        next = id ? Assignment{Assignment::Kind::Effect, id} : table.fallback;
        if (next.kind != Assignment::Kind::Host && next.kind != Assignment::Kind::Effect)
            ScheduleError("invalid_default_assignment");
    }
    if (next.kind == Assignment::Kind::Effect &&
        std::none_of(effects.begin(), effects.end(),
                     [&](const auto& e) { return e.binding.id == next.effect; }))
        ScheduleError("stale_assignment");
    if (!ignoreVisibility) {
        if (shown != table.shown.end()) {
            if (!shown->second)
                next.kind = Assignment::Kind::Hidden;
            else if (next.kind == Assignment::Kind::Hidden)
                next.kind = Assignment::Kind::Host;
        } else if (scope ? object.sceneCarrier : !object.visible)
            next.kind = Assignment::Kind::Hidden;
    }
    output = next;
    reason.clear();
    return true;
} catch (const std::exception& e) {
    reason = e.what();
    return false;
}
bool ResolveAssignment(const ScheduledObject& object, int subset, std::uint64_t scope,
                       std::uint64_t owner,
                       const std::vector<std::pair<std::string, std::string>>& defaults,
                       const AssignmentTable& table,
                       const std::vector<ScheduleDescription>& effects, Assignment& output,
                       std::string& reason) {
    return ResolveImpl(object, subset, scope, owner, defaults, table, effects, output, reason,
                       false);
}
bool ResolveHostAuxiliary(const ScheduleInput& input, std::uint64_t id, int subset, int mode,
                          bool& forward, std::string& reason) try {
    if (mode != 2 && mode != 3)
        ScheduleError("invalid_auxiliary_mode");
    const auto object = std::find_if(input.objects.begin(), input.objects.end(),
                                     [&](const auto& o) { return o.id == id; });
    if (object == input.objects.end())
        ScheduleError("auxiliary_object_missing");
    Assignment assignment;
    if (!ResolveAssignment(*object, subset, 0, 0, {}, input.assignments, input.effects, assignment,
                           reason))
        return false;
    if (assignment.kind != Assignment::Kind::Effect) {
        forward = assignment.kind == Assignment::Kind::Host;
        return true;
    }
    const auto effect =
        std::find_if(input.effects.begin(), input.effects.end(),
                     [&](const auto& e) { return e.binding.id == assignment.effect; });
    const auto valid = input.techniqueValidity.find(assignment.effect);
    if (valid == input.techniqueValidity.end())
        ScheduleError("technique_capabilities_missing");
    int selected = -1;
    // Native MMEffect passes false for UseTexture, UseSphereMap and UseToon.
    if (!SelectTechnique(*effect, mode, subset, 0, valid->second, selected, reason))
        return false;
    if (selected >= 0 && !effect->techniques[selected].script.empty())
        ScheduleError(mode == 3 ? "effect-edge-pass-not-supported"
                                : "effect-shadow-pass-not-supported");
    forward = selected < 0;
    return true;
} catch (const std::exception& e) {
    reason = e.what();
    return false;
}
}
