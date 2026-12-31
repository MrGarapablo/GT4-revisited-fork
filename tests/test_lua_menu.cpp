#include "test_framework.h"

#include "app/overlay_settings.h"
#include "gt4r/mods/lua.h"
#include "base/app_identity.h"
#include "base/config.h"
#include "base/file.h"
#include "formats/json.h"
#include "formats/png_reader.h"
#include "formats/png_writer.h"
#include "net/session.h"
#include "overlay/overlay.h"
#include "vfs/vfs.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace gt3r;
namespace {
constexpr const char* hud_ini = "[extension]\napi=1\ntype=hud\n";

struct Mods {
    std::filesystem::path root = gt4r::test::fresh("gt4r_scripted_overlays");
    IniDocument config;
    Vfs fs{nullptr};
    gt4r::mods::Host host;

    void add(const std::string& id, std::string_view source, std::string_view ini = hud_ini) {
        std::filesystem::create_directories(root / id);
        auto write = [&](const char* path, std::string_view data) {
            CHECK(write_host_file((root / id / path).string(), {reinterpret_cast<const u8*>(data.data()), data.size()}));
        };
        write("mod.ini", ini);
        write("main.lua", source);
    }
    void load() {
        fs.scan_mods(root.string(), &config);
        host.reload(&fs, config);
    }
    void allow(const std::string& id) {
        const auto* e = host.find(id);
        CHECK(e && e->available());
        if (e) e->allow(config, true);
        host.reload(&fs, config);
    }
};

struct Game {
    AppIdentity saved = app_identity();
    explicit Game(const std::string& stem) { set_app_identity({"Test", "1", stem}); }
    ~Game() { set_app_identity(saved); }
};
} // namespace

namespace {
constexpr const char* events_ini = "[extension]\napi=2\ntype=hud\nevents=on\n";
bool has_tsukuba(std::string_view label) { return label == "tsukuba"; }
} // namespace

TEST(overlay_event_races_permission_and_scope) {
    Mods m;
    const char* source = R"(function on_events_load()
        assert(not events.has_course("nowhere"))
        if events.has_course("tsukuba") then events.add_race("am_sunday", {id="club", course="tsukuba", laps=3}) end
        events.add_race("am_sunday", {id="city-2", course="mini"})
        events.add_race("am_ff", {id="club", course="mini"})
    end)";
    m.add("races", source, "[extension]\napi=2\ntype=hud\n");
    m.add("ok", source, events_ini);
    m.add("partial", R"(function on_events_load()
        events.add_race("am_sunday", {id="a", course="mini"})
        events.add_race("am_sunday", {id="b", course="mini", laps=100})
    end)", events_ini);
    m.add("many", "function on_events_load() for i=1,33 do events.add_race('am_sunday', {id='r'..i, course='mini'}) end end", events_ini);
    m.add("missing", "function on_hud(f) end", events_ini);
    m.add("outside", "function on_events_load() end function on_hud(f) events.add_race('am_sunday', {id='a', course='mini'}) end", events_ini);
    m.load();
    CHECK(!overlay::manifest(IniDocument::parse("[extension]\napi=2\ntype=hud\nevents=yes")).error.empty());
    CHECK(overlay::menu_labels(*m.host.find("ok")).action == "Allow event changes");
    CHECK(!m.host.events_active() && m.host.collect_event_races(has_tsukuba).empty()); // (nothing before the player's approval)
    for (const auto* id : {"ok", "partial", "many", "missing", "outside"}) m.allow(id);
    CHECK(m.host.events_active());
    const auto races = m.host.collect_event_races(has_tsukuba);
    CHECK(races.size() == 3); // (a script that fails adds none of its races)
    if (races.size() == 3) {
        CHECK(races[0].mod == "ok" && races[0].series == "am_sunday" && races[0].id == "club" && races[0].course == "tsukuba" && races[0].laps == 3);
        CHECK(races[1].id == "city-2" && races[1].course == "mini" && races[1].laps == 0);
        CHECK(races[2].id == "club" && races[2].series == "am_ff"); // (the id is the event's)
    }
    for (const auto* id : {"partial", "many", "missing"}) CHECK(!m.host.find(id)->active);
    CHECK(m.host.collect_event_races(has_tsukuba).size() == 3); // (the same again)
    auto& session = net::online();
    if (session.host(0, "Host", "test", 0)) {
        CHECK(!m.host.events_active() && m.host.collect_event_races(has_tsukuba).empty());
        session.close();
    }
    m.host.observe({});
    m.host.draw(overlay::Hud{});
    CHECK(m.host.find("ok")->active && !m.host.find("outside")->active);
}

TEST(overlay_event_race_ids) {
    Mods m;
    const std::pair<const char*, const char*> bad[] = {
        {"none", "{course='mini'}"}, {"empty", "{id='', course='mini'}"}, {"capital", "{id='Club', course='mini'}"},
        {"space", "{id='a b', course='mini'}"}, {"slash", "{id='a/b', course='mini'}"}, {"number", "{id=1, course='mini'}"},
        {"long", "{id='x23456789_123456789_123456789_123', course='mini'}"}, {"again", "{id='same', course='mini'}"}, {"where", "{id='a'}"}};
    for (const auto& [id, race] : bad)
        m.add(id, std::string("function on_events_load() events.add_race('am_sunday', {id='same', course='mini'}) "
                              "events.add_race('am_sunday', ") + race + ") end", events_ini);
    m.load();
    for (const auto& [id, race] : bad) {
        m.allow(id);
        CHECK(m.host.collect_event_races(has_tsukuba).empty());
        const auto* e = m.host.find(id);
        CHECK(!e->active && !e->error.empty());
        if (std::string_view(id) == "again") CHECK(e->error.find("repeated race id") != std::string::npos);
        e->allow(m.config, false); // (eight at most are on at once)
    }
}

TEST(overlay_event_race_example) {
    Game app("gt4r");
    Mods m;
    std::filesystem::copy(std::filesystem::path(GT4R_SOURCE_DIR) / "examples/mods/extra_sunday_race", m.root / "extra_sunday_race",
                          std::filesystem::copy_options::recursive);
    m.load();
    m.allow("extra_sunday_race");
    const auto races = m.host.collect_event_races(has_tsukuba);
    CHECK(races.size() == 1 && races[0].series == "am_sunday" && races[0].id == "tsukuba" && races[0].course == "tsukuba" && races[0].laps == 3);
    CHECK(m.host.collect_event_races([](std::string_view) { return false; }).empty());
    CHECK(m.host.find("extra_sunday_race")->active);
}
