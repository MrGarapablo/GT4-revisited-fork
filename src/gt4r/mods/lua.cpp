#include "gt4r/mods/lua.h"

#include <lua.hpp>
#include <algorithm>

namespace gt4r::mods {
namespace {
using namespace gt3r;
using namespace gt3r::overlay;

const char kEventsCallback = 0,
           kGtAutoItemsCallback = 0, kGtAutoSelectCallback = 0;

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

// GT Auto's texts in the same way. A line is the game's to break: a script's control characters are spaces.
struct GtAutoItemText {
    std::string_view id, label, tooltip, icon;
};
struct GtAutoRequestText {
    std::string_view message, replace_car, title, working_message, done_message;
    s64 cost = 0;
    int paint = 0;
};
struct GtAutoQuery {
    std::string_view item, car, car_name;
    s64 credits = 0;
    const std::function<bool(std::string_view)>* has_car = nullptr;
};
OUT_OF_LUA std::string one_line(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (u8(c) < 32 || c == 127) c = ' ';
    return out;
}
OUT_OF_LUA bool has_item(const std::vector<GtAutoItem>& items, const std::string& mod, std::string_view id) {
    return std::any_of(items.begin(), items.end(), [&](const GtAutoItem& i) { return i.mod == mod && i.id == id; });
}
OUT_OF_LUA void keep_item(std::vector<GtAutoItem>& out, const std::string& mod, const GtAutoItemText& t) {
    GtAutoItem& i = out.emplace_back();
    i.mod = mod, i.id = t.id, i.label = one_line(t.label), i.tooltip = one_line(t.tooltip), i.icon = t.icon;
}
OUT_OF_LUA void keep_request(GtAutoRequest& out, const GtAutoRequestText& t) {
    out.message = one_line(t.message), out.replace_car = t.replace_car, out.title = t.title;
    out.working_message = one_line(t.working_message), out.done_message = one_line(t.done_message);
    out.cost = t.cost, out.paint = t.paint;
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

// A text of the table at `at`, empty when it has none; it stays on the stack with the view.
static std::string_view gtauto_text(lua_State* l, int at, const char* name, size_t max) {
    lua_getfield(l, at, name);
    if (lua_isnil(l, -1)) return {};
    size_t len = 0;
    const char* s = lua_type(l, -1) == LUA_TSTRING ? lua_tolstring(l, -1, &len) : nullptr;
    if (!s || len > max) luaL_error(l, "GT Auto's '%s' must be a text of at most %d characters", name, int(max));
    return {s, len};
}
static lua_Integer gtauto_number(lua_State* l, int at, const char* name, lua_Integer max) {
    lua_getfield(l, at, name);
    const lua_Integer n = lua_isnil(l, -1) ? 0 : luaL_checkinteger(l, -1);
    if (n < 0 || n > max) luaL_error(l, "GT Auto's '%s' is out of range (0 to %d)", name, int(max));
    return n;
}

struct Items final : OfflineCall {
    std::vector<GtAutoItem> out;
    size_t before = 0;
    void finish(bool success) override {
        if (!success) out.resize(before);
        before = out.size();
    }
    int invoke(lua_State* l, const Extension& mod) override {
        lua_rawgetp(l, LUA_REGISTRYINDEX, &kGtAutoItemsCallback);
        lua_call(l, 0, 1);
        if (lua_isnil(l, -1)) return 0;
        const int list = lua_gettop(l);
        if (!lua_istable(l, list)) return luaL_error(l, "on_gtauto_items must return a table or nil");
        const size_t count = lua_rawlen(l, list);
        if (count > 8) return luaL_error(l, "too many GT Auto items");
        for (size_t i = 1; i <= count; ++i) {
            lua_rawgeti(l, list, lua_Integer(i));
            const int at = lua_gettop(l);
            if (!lua_istable(l, at)) return luaL_error(l, "a GT Auto item must be a table");
            GtAutoItemText t;
            t.id = gtauto_text(l, at, "id", 32);
            if (t.id.empty() || t.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != t.id.npos)
                return luaL_error(l, "a GT Auto item needs an id of a-z, 0-9, _ and -");
            if (has_item(out, mod.id, t.id)) return luaL_error(l, "repeated GT Auto item '%s'", t.id.data());
            t.label = gtauto_text(l, at, "label", 32);
            if (t.label.empty()) return luaL_error(l, "a GT Auto item needs a label");
            t.tooltip = gtauto_text(l, at, "tooltip", 160);
            t.icon = gtauto_text(l, at, "icon", 48);
            keep_item(out, mod.id, t);
            lua_settop(l, list);
        }
        return 0;
    }
};

struct Selection final : OfflineCall {
    GtAutoQuery q;
    GtAutoRequest out;
    void finish(bool success) override { if (!success) out = {}; }
    static int has_car(lua_State* l) {
        auto* call = dynamic_cast<Selection*>(current_call(l));
        if (!call) return luaL_error(l, "has_car outside on_gtauto_select");
        size_t len;
        const char* s = luaL_checklstring(l, 1, &len);
        lua_pushboolean(l, (*call->q.has_car)(std::string_view(s, len)));
        return 1;
    }
    static void string(lua_State* l, const char* name, std::string_view value) {
        if (value.empty()) return;
        size_t n = std::min<size_t>(value.size(), 96);
        while (n && n < value.size() && (u8(value[n]) & 0xc0) == 0x80) --n;
        lua_pushlstring(l, value.data(), n);
        lua_setfield(l, -2, name);
    }
    int invoke(lua_State* l, const Extension&) override {
        lua_rawgetp(l, LUA_REGISTRYINDEX, &kGtAutoSelectCallback);
        lua_pushlstring(l, q.item.data(), q.item.size());
        lua_createtable(l, 0, 4);
        string(l, "car", q.car);
        string(l, "car_name", q.car_name);
        lua_pushinteger(l, lua_Integer(q.credits));
        lua_setfield(l, -2, "credits");
        lua_pushcfunction(l, has_car);
        lua_setfield(l, -2, "has_car");
        lua_call(l, 2, 1);
        if (lua_isnil(l, -1)) return 0;
        const int at = lua_gettop(l);
        if (!lua_istable(l, at)) return luaL_error(l, "on_gtauto_select must return a table or nil");
        GtAutoRequestText t;
        t.message = gtauto_text(l, at, "message", 256);
        t.replace_car = gtauto_text(l, at, "replace_car", 64);
        t.title = gtauto_text(l, at, "title", 48);
        t.working_message = gtauto_text(l, at, "working_message", 160);
        t.done_message = gtauto_text(l, at, "done_message", 160);
        t.cost = s64(gtauto_number(l, at, "cost", 100'000'000));
        t.paint = int(gtauto_number(l, at, "paint", 127));
        keep_request(out, t);
        return 0;
    }

};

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
    if (mod.gtauto) {
        lua_getglobal(l, "on_gtauto_items");
        if (!lua_isfunction(l, -1)) luaL_error(l, "expected function on_gtauto_items");
        lua_rawsetp(l, LUA_REGISTRYINDEX, &kGtAutoItemsCallback);
        lua_getglobal(l, "on_gtauto_select");
        if (!lua_isfunction(l, -1)) luaL_error(l, "expected function on_gtauto_select");
        lua_rawsetp(l, LUA_REGISTRYINDEX, &kGtAutoSelectCallback);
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

bool Host::gtauto_active() const { return offline_active(&Permissions::gtauto); }

std::vector<GtAutoItem> Host::collect_gtauto_items() {
    Items call;
    run_offline(&Permissions::gtauto, call);
    return std::move(call.out);
}

GtAutoRequest Host::select_gtauto_item(std::string_view mod, std::string_view item, std::string_view car, std::string_view car_name,
                                      s64 credits, const std::function<bool(std::string_view)>& has_car) {
    if (mod.empty()) return {};
    Selection call;
    call.q = {item, car, car_name, credits, &has_car};
    run_offline(&Permissions::gtauto, call, mod);
    return std::move(call.out);
}

} // namespace gt4r::mods
