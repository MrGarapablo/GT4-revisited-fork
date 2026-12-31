#include "gt4r/mods/lua.h"

#include <lua.hpp>
#include <algorithm>

namespace gt4r::mods {
namespace {
using namespace gt3r;
using namespace gt3r::overlay;

const char kEventsCallback = 0;

// A race as the script gives it: views of texts that stay on its stack.
struct RaceRequest {
    std::string_view series, id, course;
    int laps = 0;
};

// What needs destructors stays out of the Lua callbacks, never inlined into them: a Lua error leaves a callback by longjmp,
// which unwinds its frame on Windows.
#ifdef _MSC_VER
#define OUT_OF_LUA __declspec(noinline)
#else
#define OUT_OF_LUA __attribute__((noinline))
#endif
OUT_OF_LUA bool has_race(const std::vector<EventRaceAddition>& races, const std::string& mod, const RaceRequest& r) {
    return std::any_of(races.begin(), races.end(),
                       [&](const EventRaceAddition& a) { return a.mod == mod && a.series == r.series && a.id == r.id; });
}
OUT_OF_LUA void keep_race(std::vector<EventRaceAddition>& out, const std::string& mod, const RaceRequest& r) {
    EventRaceAddition& a = out.emplace_back();
    a.mod = mod, a.series = r.series, a.id = r.id, a.course = r.course, a.laps = r.laps;
}

struct Races final : OfflineCall {
    std::vector<EventRaceAddition> out;
    const std::function<bool(std::string_view)>& courses;
    const Extension* mod = nullptr;
    size_t before = 0;
    explicit Races(const std::function<bool(std::string_view)>& has) : courses(has) {}
    int invoke(lua_State* l, const Extension& e) override {
        mod = &e;
        lua_rawgetp(l, LUA_REGISTRYINDEX, &kEventsCallback);
        lua_call(l, 0, 0);
        return 0;
    }
    void finish(bool success) override {
        if (!success) out.resize(before);
        before = out.size();
    }
};

static int has_course(lua_State* l) {
    auto* call = dynamic_cast<Races*>(current_call(l));
    if (!call) return luaL_error(l, "events.has_course outside on_events_load");
    size_t len;
    const char* s = luaL_checklstring(l, 1, &len);
    lua_pushboolean(l, call->courses(std::string_view(s, len)));
    return 1;
}
static std::string_view race_text(lua_State* l, const char* name, size_t max) {
    lua_getfield(l, 2, name); // (left there: the race's texts are copied at the end)
    size_t len = 0;
    const char* s = lua_type(l, -1) == LUA_TSTRING ? lua_tolstring(l, -1, &len) : nullptr;
    if (!len || len > max) luaL_error(l, "events.add_race needs a text '%s' of 1 to %d characters", name, int(max));
    return {s, len};
}
static int add_race(lua_State* l) {
    auto* call = dynamic_cast<Races*>(current_call(l));
    if (!call) return luaL_error(l, "events.add_race outside on_events_load");
    if (call->out.size() - call->before >= 32) return luaL_error(l, "too many races added");
    size_t len;
    const char* series = luaL_checklstring(l, 1, &len);
    if (!len || len > 48) return luaL_argerror(l, 1, "invalid event");
    luaL_checktype(l, 2, LUA_TTABLE);
    RaceRequest r;
    r.series = {series, len};
    r.id = race_text(l, "id", 32);
    if (r.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != r.id.npos)
        return luaL_error(l, "a race's id takes a-z, 0-9, _ and -");
    if (has_race(call->out, call->mod->id, r)) return luaL_error(l, "repeated race id '%s'", r.id.data());
    r.course = race_text(l, "course", 64);
    lua_getfield(l, 2, "laps");
    if (!lua_isnil(l, -1)) {
        const auto laps = luaL_checkinteger(l, -1);
        if (laps < 1 || laps > 99) return luaL_error(l, "laps out of range (1 to 99)");
        r.laps = int(laps);
    }
    keep_race(call->out, call->mod->id, r);
    return 0;
}

void install(lua_State* l, const Permissions& mod) {
    if (mod.events) {
        lua_newtable(l);
        lua_pushcfunction(l, has_course);
        lua_setfield(l, -2, "has_course");
        lua_pushcfunction(l, add_race);
        lua_setfield(l, -2, "add_race");
        lua_setglobal(l, "events");
    }
}

void bind_callbacks(lua_State* l, const Permissions& mod) {
    if (mod.events) {
        lua_getglobal(l, "on_events_load");
        if (!lua_isfunction(l, -1)) luaL_error(l, "expected function on_events_load");
        lua_rawsetp(l, LUA_REGISTRYINDEX, &kEventsCallback);
    }
}

constexpr GameBindings bindings{install, bind_callbacks};
} // namespace

Host::Host() : gt3r::overlay::Host(&bindings) {}

bool Host::events_active() const { return offline_active(&Permissions::events); }

std::vector<EventRaceAddition> Host::collect_event_races(const std::function<bool(std::string_view)>& has_course) {
    Races call(has_course);
    run_offline(&Permissions::events, call);
    return std::move(call.out);
}

} // namespace gt4r::mods
