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

TEST(overlay_gtauto_items_and_requests) {
    constexpr const char* ini = "[extension]\napi=2\ntype=hud\ngtauto=on\n";
    Mods m;
    const char* source = R"(
        function on_gtauto_items() return {{id="work", label="Work\nshop", tooltip="Tip"}, {id="other", label="Other"}} end
        function on_gtauto_select(id, g)
            assert(g.car == "road" and g.car_name == "Road Car" and g.credits == 500 and not g.has_car("nowhere"))
            if id == "other" then return nil end
            if not g.has_car("race") then return {message="No"} end
            return {replace_car="race", cost=400, paint=2, done_message="All\ndone"}
        end)";
    const std::string rest = " function on_gtauto_select() end", offer = "function on_gtauto_items() end function on_gtauto_select() return ";
    m.add("off", source, "[extension]\napi=2\ntype=hud\n");
    m.add("shop", source, ini);
    m.add("unnamed", "function on_gtauto_items() return {{id='x', label='X'}, {id='y'}} end" + rest, ini);
    m.add("twice", "function on_gtauto_items() return {{id='x', label='X'}, {id='x', label='Y'}} end" + rest, ini);
    m.add("many", "function on_gtauto_items() local t={} for i=1,9 do t[i]={id='i'..i, label='X'} end return t end" + rest, ini);
    m.add("missing", "function on_gtauto_items() end", ini);
    m.add("costly", offer + "{replace_car='race', cost=-1} end", ini);
    m.add("wordy", offer + "{replace_car='race', title='123456789 123456789 123456789 123456789 123456789 123456789 123456789 123456789 1'} end", ini);
    m.load();
    CHECK(!overlay::manifest(IniDocument::parse("[extension]\napi=2\ntype=hud\ngtauto=yes")).error.empty());
    CHECK(overlay::menu_labels(*m.host.find("shop")).action == "Allow GT Auto changes");
    CHECK(m.host.find("shop")->digest != m.host.find("off")->digest);
    CHECK(!m.host.gtauto_active() && m.host.collect_gtauto_items().empty()); // (nothing before the player's approval)
    m.allow("shop");
    const auto items = m.host.collect_gtauto_items();
    CHECK(items.size() == 2);
    if (items.size() == 2) CHECK(items[0].mod == "shop" && items[0].id == "work" && items[0].label == "Work shop" && items[0].tooltip == "Tip");
    for (const auto* id : {"unnamed", "twice", "many", "missing"}) {
        m.allow(id);
        CHECK(m.host.collect_gtauto_items().size() == 2); // (a script that fails adds none of its buttons)
        CHECK(!m.host.find(id)->active && !m.host.find(id)->error.empty());
    }
    const std::function<bool(std::string_view)> none = [](std::string_view) { return false; };
    const std::function<bool(std::string_view)> race = [](std::string_view car) { return car == "race"; };
    auto select = [&](const char* mod, const char* item, const std::function<bool(std::string_view)>& has) {
        return m.host.select_gtauto_item(mod, item, "road", "Road Car", 500, has);
    };
    CHECK(select("shop", "work", none).message == "No" && select("shop", "work", none).replace_car.empty());
    CHECK(select("shop", "other", race).replace_car.empty() && select("nobody", "work", race).replace_car.empty());
    const auto r = select("shop", "work", race);
    CHECK(r.replace_car == "race" && r.cost == 400 && r.paint == 2 && r.done_message == "All done");
    // A request out of range is dropped whole and stops the script.
    for (const auto* id : {"costly", "wordy"}) {
        m.allow(id);
        CHECK(select(id, "work", race).replace_car.empty() && !m.host.find(id)->active);
    }
    auto& session = net::online();
    if (session.host(0, "Host", "test", 0)) {
        CHECK(!m.host.gtauto_active() && m.host.collect_gtauto_items().empty() && select("shop", "work", race).replace_car.empty());
        session.close();
    }
    CHECK(m.host.find("shop")->active);
}

TEST(overlay_gtauto_example) {
    Game app("gt4r");
    Mods m;
    std::filesystem::copy(std::filesystem::path(GT4R_SOURCE_DIR) / "examples/mods/racing_modification", m.root / "racing_modification",
                          std::filesystem::copy_options::recursive);
    m.load();
    m.allow("racing_modification");
    const auto items = m.host.collect_gtauto_items();
    CHECK(items.size() == 1 && m.host.find_image("racing_modification", items[0].icon) && !m.host.find_image("other", items[0].icon));
    auto select = [&](const char* car, bool there) {
        return m.host.select_gtauto_item("racing_modification", items[0].id, car, car, 0, [there](std::string_view) { return there; });
    };
    const auto r = select("s2000_e_99", true);
    CHECK(r.replace_car == "s2000_lm_race_00" && r.cost == 200'000 && m.host.find_image("racing_modification", r.title));
    CHECK(select("s2000_e_99", false).replace_car.empty() && !select("civic_sir2_92", true).message.empty());
    CHECK(m.host.find("racing_modification")->active);
}
