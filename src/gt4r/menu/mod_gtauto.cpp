#include "gt4r/menu/mod_gtauto.h"

#include "gt4r/menu/faces_car.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/no_card.h"
#include "gt4r/menu/runtime_internal.h"

#include "base/log.h"
#include "formats/png_reader.h"
#include "overlay/overlay.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace gt4r::menu {

using script::Value;

namespace {

// The mods' hooks, where they apply: Gran Turismo mode offline, with the disc's own career (a campaign sets its own rules).
gt3r::overlay::Host* active_host(Runtime& rt) {
    gt3r::overlay::Host* host = rt.config().overlays;
    return host && !rt.config().campaign && rt.project_name() == "gtmode" && host->gtauto_active() ? host : nullptr;
}

struct ButtonTarget {
    std::string mod, item;
};
std::map<std::string, ButtonTarget> g_buttons;

// The workshop scene a conversion plays: the disc's own oil change page (the mechanic walks over, lies on the cart and
// slides under the car on the jack), dressed for the mod's work. The car is changed while it is up on the jack.
constexpr const char* kRootPage = "GTAutoRoot";
constexpr const char* kScenePage = "OilChangeRoot";
constexpr float kSwapStart = 13.0f; // seconds into the motion: the mechanic is under the car
constexpr int kKeepFrames = 4;      // the picture with the old car kept
constexpr int kDissolveFrames = 90; // and dissolved into the new one
constexpr int kLoadFrames = 600;    // the longest wait for the page's car
constexpr int kShowFrames = 120;    // the finished car on its turntable before the notice

// The sounds of the work, by the motion's time (the oil change's own jack and the pit crew's tools).
struct Cue {
    float at;
    const char* sound;
};
constexpr Cue kCues[] = {{0.0f, "oil_jackup"}, {8.6f, "wheelgun"},  {9.5f, "wheelgun"},  {10.3f, "dropnut"},  {11.0f, "wheelgun"},
                         {12.0f, "dropnut"},   {12.8f, "droptire"}, {23.1f, "oil_jackdown"}}; // (no tools once the car is changed)

struct WorkScene {
    enum class Phase { Idle, Opening, Working, Keeping, Dissolving, Showing, Closing };
    Phase phase = Phase::Idle;
    Runtime* runtime = nullptr;
    int frame = 0; // of the phase
    size_t cue = 0;
    bool converted = false, failed = false, skipped = false;
    std::string mod;
    gt3r::overlay::GtAutoAction action;
    // What the page had before it was dressed, put back when it is left.
    struct Saved {
        std::weak_ptr<LiveWidget> widget;
        std::string property;
        Value value;
    };
    std::vector<Saved> saved;
};
WorkScene g_scene;

std::shared_ptr<LiveWidget> find_recursive(LiveWidget* root, const std::string& name) {
    if (!root) return nullptr;
    for (const auto& c : root->children) {
        if (c->name == name) return c;
        if (auto found = find_recursive(c.get(), name)) return found;
    }
    return nullptr;
}

void play_se(Runtime& rt, const char* name) {
    const Value arg = Value::string(name);
    rt.sound("sound", "play", script::Args(&arg, 1));
}

void set_button_visuals(const std::shared_ptr<LiveWidget>& w, const std::string& text, const std::string& icon_path,
                        bool& wrote_text, bool& wrote_icon) {
    if (!w) return;
    if (w->data.type == "TextFace" || w->data.type == "MTextFace") {
        auto& props = w->data.properties;
        props.erase(std::remove_if(props.begin(), props.end(), [](const Property& p) {
            return p.name == "key" || p.name == "pack_pw" || p.name == "pack_ph";
        }), props.end());
        w->set_property("text", Value::string(text));
        w->set_property("adjust_scale", Value::integer(1));
        // Give the label enough width and place it cleanly below the 84x84 square icon.
        w->set_property("x", Value::number(-24.0f));
        w->set_property("y", Value::number(82.0f));
        w->set_property("w", Value::number(140.0f));
        wrote_text = true;
    } else if (w->data.type == "ImageFace" || w->data.type == "MImageFace") {
        if (!icon_path.empty()) {
            w->set_property("visible", Value::integer(1));
            w->set_property("from_disk", Value::integer(0));
            w->set_property("image_path", Value::string(icon_path));
            // Square icon geometry matching the other GT Auto shop icons (Wash / Oil / Wheel).
            w->set_property("x", Value::number(4.0f));
            w->set_property("y", Value::number(0.0f));
            w->set_property("w", Value::number(84.0f));
            w->set_property("h", Value::number(84.0f));
            wrote_icon = true;
        } else if (w->name != "bg" && w->name != "bgf") {
            w->set_property("visible", Value::integer(0));
        }
    }
    for (const auto& c : w->children) set_button_visuals(c, text, icon_path, wrote_text, wrote_icon);
}

void open_notice(Runtime& rt, const std::string& text, int kind = 2) {
    const Value open = rt.vm().attribute(rt.project_value(), "openConfirmDialog");
    if (open.kind != script::Kind::Function) return;
    rt.queue_function(open, {rt.context(), Value::integer(kind), Value::string(text)}, "gtauto lua notice");
}

void start_page(Runtime& rt, const char* name) {
    const Value page = rt.vm().lookup(std::string("GTmodeProject::") + name);
    if (page.is_nil()) return;
    const Value start = rt.vm().lookup("GTmodeProject::start_page");
    if (start.kind == script::Kind::Function) return rt.queue_function(start, {rt.context(), page}, "gtauto lua page");
    const Value own = rt.vm().attribute(rt.context(), "startPage");
    if (own.kind == script::Kind::Function) rt.queue_function(own, {page}, "gtauto lua page");
}

void call_script(Runtime& rt, const char* name, std::vector<Value> args) {
    const Value fn = rt.vm().lookup(std::string("GTmodeProject::") + name);
    if (fn.kind == script::Kind::Function) rt.queue_function(fn, std::move(args), name);
}

void show_cursor(Runtime& rt, bool on) {
    if (const auto context = rt.context().as<Object>()) context->set("cursor_visible", Value::integer(on));
}

void next_phase(WorkScene::Phase p) { g_scene.phase = p, g_scene.frame = 0; }

void dress(const std::shared_ptr<LiveWidget>& w, const char* property, const Value& v) {
    if (!w) return;
    const auto had = std::find_if(g_scene.saved.begin(), g_scene.saved.end(),
                                  [&](const WorkScene::Saved& s) { return s.widget.lock() == w && s.property == property; });
    if (had == g_scene.saved.end()) g_scene.saved.push_back({w, property, w->get(property)});
    w->set_property(property, v);
}

void end_scene(Runtime& rt) {
    for (const WorkScene::Saved& s : g_scene.saved)
        if (const auto w = s.widget.lock()) w->set_property(s.property, s.value);
    show_cursor(rt, true);
    g_scene = {};
}

std::shared_ptr<LiveWidget> scene_page(Runtime& rt) {
    for (const auto& p : rt.open_pages())
        if (p->name == kScenePage) return p;
    return nullptr;
}

void set_tip(LiveWidget& page, const std::string& text) {
    const auto common = page.child("Common");
    const auto bar = common ? common->child("ToolTip") : nullptr;
    if (const auto tip = bar ? bar->child("tip") : nullptr) tip->set("value", Value::string(text));
}

// The oil change's page as the workshop: its gauge and buttons away, the work's price and the mod's title in their places.
void dress_page(Runtime& rt, LiveWidget& page) {
    for (const char* name : {"Gauge", "Change", "Exit"}) dress(page.child(name), "visible", Value::integer(0));
    if (const auto title = page.child("Title")) {
        const auto bg = title->child("bg");
        const std::string& image = g_scene.action.title;
        if (!image.empty() && rt.config().overlays->find_image(g_scene.mod, image))
            dress(bg, "image_path", Value::string("lua_gtauto_icon/" + g_scene.mod + "/" + image));
        else dress(bg, "visible", Value::integer(0));
    }
    if (const auto price = page.child("Price")) {
        if (g_scene.action.cost <= 0) dress(price, "visible", Value::integer(0));
        const Value money = rt.vm().lookup("main::menu::MUtility::GetMoneyString");
        const Value cost[] = {Value::integer(s32(g_scene.action.cost))};
        if (const auto label = price->child("label"); label && money.kind == script::Kind::Function)
            label->set_property("text", rt.vm().call(money, script::Args(cost, 1))); // (the page's start writes its own again)
    }
    show_cursor(rt, false);
}

// The credits taken and the garage's car replaced, at once and saved.
bool convert_car(Runtime& rt) {
    const auto n = natives_of(rt);
    if (!n) return false;
    GameState& st = n->state();
    const gt3r::overlay::GtAutoAction& a = g_scene.action;
    if (st.money < a.cost || st.riding_car < 0 || size_t(st.riding_car) >= st.garage.size()) return false;
    CarRecord r;
    if (!set_car(n->db(), r, a.replace_car, a.paint)) return false;
    make_used_condition(n->db(), r, 0);
    st.money -= a.cost;
    GarageEntry& e = st.garage[size_t(st.riding_car)];
    const std::string old_car = e.car;
    e.car = a.replace_car;
    e.day = st.today;
    e.odometer = 0;
    e.record = r;
    entry_from_record(n->db(), e);
    st.need_save = true;
    autosave(rt);
    LOG_INFO("Lua GT Auto: converted '%s' -> '%s' for %lld Cr. (remaining %lld Cr.)", old_car.c_str(), e.car.c_str(), (long long)a.cost,
             (long long)st.money);
    return true;
}

// The converted car put on the page's face where the other stood, with the header's name and credits.
void change_car(Runtime& rt, const std::shared_ptr<LiveWidget>& page, const std::shared_ptr<LiveWidget>& face, CarModelObject& model) {
    g_scene.converted = true;
    g_scene.failed = !convert_car(rt);
    if (!g_scene.failed) {
        script::Vm& vm = rt.vm();
        const Value car = vm.attribute(vm.attribute(vm.lookup("main::game"), "garage"), "riding_car");
        if (const auto garage = vm.member(widget_value(face), "car_garage"); garage && !car.is_nil()) garage->set(vm, car);
        call_script(rt, "refreshRideCar", {widget_value(page), rt.context()});
        call_script(rt, "refreshMoney", {widget_value(page)});
    }
    model.m.warp();
    model.m.cur_alpha = model.m.alpha = 1, model.m.alpha_speed = model.m.alpha_step = 0;
    model.m.keep_picture = false, model.m.dissolve = 1, model.m.dissolve_step = 1.0f / kDissolveFrames;
}

// The motion at its end: the car off the jack, the mechanic gone.
void finish_motion(CarMotion& m) { m.clock.running = false, m.clock.base = u32(std::ceil(m.option_length * 60)) + 1; }

std::shared_ptr<CarModelObject> car_model(Runtime& rt, const std::shared_ptr<LiveWidget>& face) {
    return face ? rt.vm().attribute(widget_value(face), "car_model").as<CarModelObject>() : nullptr;
}

// The notice over the finished car, then GT Auto's own page again.
void close_scene(Runtime& rt) {
    next_phase(WorkScene::Phase::Closing);
    const std::string text = g_scene.failed ? "Could not convert the car." : g_scene.action.done_message;
    const Value open = rt.vm().attribute(rt.project_value(), "openConfirmDialog");
    if (text.empty() || open.kind != script::Kind::Function) return start_page(rt, kRootPage);
    show_cursor(rt, true);
    Runtime* rtp = &rt;
    const int kind = g_scene.failed ? 2 : 0;
    const Value runner = script::Vm::native("lua_gtauto_done", [rtp, open, text, kind](script::Vm& vm, const Value&, script::Args) {
        vm.then_call(open, {rtp->context(), Value::integer(kind), Value::string(text)}, [rtp](script::Vm&, const Value&) {
            start_page(*rtp, kRootPage);
            return Value{};
        });
        return Value{};
    });
    rt.queue_function(runner, {}, "gtauto lua done");
}

} // namespace

std::optional<gt3r::Tex1::Image> gtauto_icon_image(const gt3r::overlay::Host& host, std::string_view path) {
    constexpr std::string_view kPrefix = "lua_gtauto_icon/";
    if (!path.starts_with(kPrefix)) return std::nullopt;
    const std::string_view rest = path.substr(kPrefix.size());
    const size_t slash = rest.find('/');
    if (slash == std::string_view::npos || slash == 0 || slash + 1 >= rest.size()) return std::nullopt;
    const std::string_view mod_id = rest.substr(0, slash);
    const std::string_view image_name = rest.substr(slash + 1);
    const std::shared_ptr<const gt3r::PngImage> png = host.find_image(mod_id, image_name);
    if (!png || !png->width || !png->height) return std::nullopt;
    gt3r::Tex1::Image out;
    out.width = png->width;
    out.height = png->height;
    out.rgba = png->rgba;
    return out;
}

void gtauto_page(Runtime& rt) {
    gt3r::overlay::Host* host = active_host(rt);
    if (!host) return;
    LiveWidget* page = rt.current_page();
    if (!page || page->name != kRootPage) return;

    const std::shared_ptr<LiveWidget> model = find_recursive(page, "Wing");
    if (!model) return;
    LiveWidget* parent = model->parent_widget();
    if (!parent) return;
    // (The scripts are asked once a page, not every picture.)
    if (std::any_of(parent->children.begin(), parent->children.end(), [](const auto& c) { return c->name.starts_with("lua_gtauto_"); })) return;

    const auto items = host->collect_gtauto_items();
    if (items.empty()) return;

    const std::optional<Rect> base = model->data.rect("geometry");
    const float base_x = base ? base->x : 380.0f;
    const float base_y = base ? base->y : 310.0f;

    int idx = 0;
    for (const gt3r::overlay::GtAutoItem& item : items) {
        const std::string wname = "lua_gtauto_" + item.mod + "_" + item.id;
        g_buttons[wname] = {item.mod, item.id};
        if (parent->child(wname)) {
            ++idx;
            continue;
        }
        std::shared_ptr<LiveWidget> btn = model->copy();
        btn->rename(wname);
        // Detach cloned Wing script handlers so focusing this button does not animate the original Wing Shop icon.
        btn->members.erase("onFocusEnter");
        btn->members.erase("onFocusLeave");
        btn->members.erase("onActivate");
        btn->set_property("tooltip_key", Value::string({}));
        btn->set_property("tooltip_text", Value::string(item.tooltip.empty() ? item.label : item.tooltip));
        // Place extra entries cleanly along the upper-right arc, mirroring Car Wash on the left.
        btn->set_property("x", Value::number(base_x + 58.0f));
        btn->set_property("y", Value::number(std::max(72.0f, base_y - 128.0f - float(idx) * 104.0f)));
        btn->set_property("w", Value::number(96.0f));
        btn->set_property("h", Value::number(108.0f));

        std::string icon_path;
        if (!item.icon.empty() && host->find_image(item.mod, item.icon)) {
            icon_path = "lua_gtauto_icon/" + item.mod + "/" + item.icon;
        }
        bool wrote_text = false, wrote_icon = false;
        set_button_visuals(btn, item.label, icon_path, wrote_text, wrote_icon);
        if (!wrote_text) btn->set_property("text", Value::string(item.label));
        parent->append(btn);
        LOG_INFO("Lua GT Auto hook (%s): added button '%s' ('%s', icon='%s') to GTAutoRoot",
                 item.mod.c_str(), wname.c_str(), item.label.c_str(), icon_path.c_str());
        ++idx;
    }
}

void gtauto_tick(Runtime& rt) {
    using Phase = WorkScene::Phase;
    if (g_scene.phase == Phase::Idle) return;
    if (g_scene.runtime != &rt || rt.project_name() != "gtmode") {
        g_scene = {}; // (its page went with its project)
        return;
    }
    ++g_scene.frame;
    const std::shared_ptr<LiveWidget> page = scene_page(rt);
    if (!page) {
        // Not there yet, or left again.
        if (g_scene.phase != Phase::Opening || g_scene.frame > kLoadFrames) end_scene(rt);
        return;
    }
    const std::shared_ptr<LiveWidget> face = page->child("CarFace");
    const std::shared_ptr<CarModelObject> model = car_model(rt, face);
    if (!model) return;
    CarMotion& m = model->m;
    if (g_scene.phase != Phase::Closing) {
        dress_page(rt, *page);
        set_tip(*page, g_scene.phase == Phase::Showing ? std::string() : g_scene.action.working_message);
    }

    const auto work_time = [&] { return m.clock.time(rt.motion_frame(), m.option_length, m.option_loop_start); };
    if (g_scene.phase == Phase::Working || g_scene.phase == Phase::Keeping || g_scene.phase == Phase::Dissolving)
        while (!g_scene.skipped && g_scene.cue < std::size(kCues) && work_time() >= kCues[g_scene.cue].at) play_se(rt, kCues[g_scene.cue++].sound);

    switch (g_scene.phase) {
    case Phase::Opening:
        // The page in and its car shown whole, as when the player presses the oil change's button.
        if (transition_phase(rt.vm().attribute(rt.context(), "transition")) >= 0 || rt.script_running()) break;
        if (m.cur_alpha < 1 && g_scene.frame < kLoadFrames) break;
        face->set("quality_level", Value::integer(0));
        m.clock.loop = false;
        m.clock.play(rt.motion_frame());
        LOG_INFO("Lua GT Auto: workshop scene, %.2f s", double(m.option_length));
        next_phase(Phase::Working);
        break;
    case Phase::Working: {
        const bool over = !m.has_option_motion || work_time() >= m.option_length;
        if (!g_scene.converted && (over || g_scene.skipped || work_time() >= kSwapStart)) {
            m.keep_picture = true;
            next_phase(Phase::Keeping);
        } else if (g_scene.converted && over) {
            m.motion = 1; // (the turntable, as the oil change ends)
            face->set("quality_level", Value::integer(1));
            play_se(rt, "buy");
            next_phase(Phase::Showing);
        }
        break;
    }
    case Phase::Keeping:
        if (g_scene.frame <= kKeepFrames) break;
        if (g_scene.skipped) finish_motion(m);
        change_car(rt, page, face, *model);
        next_phase(Phase::Dissolving);
        break;
    case Phase::Dissolving:
        if (m.dissolve <= 0 || g_scene.frame > kLoadFrames) m.dissolve = 0, next_phase(Phase::Working);
        break;
    case Phase::Showing:
        if (g_scene.frame >= kShowFrames) close_scene(rt);
        break;
    case Phase::Closing:
    case Phase::Idle:
        break;
    }
}

bool gtauto_key(Runtime& rt, Key key) {
    using Phase = WorkScene::Phase;
    if (g_scene.phase == Phase::Idle || g_scene.runtime != &rt) return false;
    const LiveWidget* top = rt.current_page();
    if (g_scene.phase == Phase::Closing && top && top->name != kScenePage) return false; // (the notice's)
    // Accept, cancel or start during the work: straight to the finished car. Every other key does nothing.
    if (g_scene.phase == Phase::Working && g_scene.frame > 30 && (key == Key::Accept || key == Key::Cancel || key == Key::Start)) {
        g_scene.skipped = true;
        if (g_scene.converted)
            if (const auto page = scene_page(rt))
                if (const auto model = car_model(rt, page->child("CarFace"))) finish_motion(model->m);
    }
    return true;
}

bool gtauto_activate(Runtime& rt, LiveWidget& page, LiveWidget& focus) {
    if (page.name != kRootPage) return false;
    gt3r::overlay::Host* host = active_host(rt);
    if (!host) return false;
    if (g_scene.phase != WorkScene::Phase::Idle) return true;
    const auto it = g_buttons.find(focus.name);
    if (it == g_buttons.end()) return false;

    const auto n = natives_of(rt);
    if (!n) return true;
    GameState& s = n->state();
    if (s.riding_car < 0 || size_t(s.riding_car) >= s.garage.size() || !s.garage[size_t(s.riding_car)].used) {
        open_notice(rt, "No car selected.");
        return true;
    }
    const std::string car_label = s.garage[size_t(s.riding_car)].car;
    const db::CarEntry* ce = n->db().car(car_label);
    const std::string car_name = ce ? ce->name : car_label;
    const auto has_car = [n](std::string_view lbl) {
        return n->db().code(kCarTable, std::string(lbl)) != kNoCode;
    };

    const std::string mod = it->second.mod;
    const gt3r::overlay::GtAutoAction action =
        host->select_gtauto_item(mod, it->second.item, car_label, car_name, s.money, has_car);

    if (!action.confirm.empty() && !action.replace_car.empty()) {
        if (!has_car(action.replace_car)) {
            open_notice(rt, "Target car not found: " + action.replace_car);
            return true;
        }
        if (s.money < action.cost) {
            play_se(rt, "disable");
            open_notice(rt, !action.message.empty() ? action.message : "Not enough credits.");
            return true;
        }
        const Value open = rt.vm().attribute(rt.project_value(), "openConfirmDialog");
        if (open.kind != script::Kind::Function) return true;
        Runtime* rtp = &rt;
        const Value runner = script::Vm::native("lua_gtauto_confirm", [rtp, n, action, open, mod](script::Vm& vm, const Value&, script::Args) {
            vm.then_call(open, {rtp->context(), Value::integer(1), Value::string(action.confirm)},
                         [rtp, n, action, mod](script::Vm&, const Value& ans) {
                             if (!ans.truthy()) return Value{};
                             CarRecord test_r;
                             if (!set_car(n->db(), test_r, action.replace_car, action.paint)) {
                                 play_se(*rtp, "disable");
                                 open_notice(*rtp, "Could not build target car.");
                                 return Value{};
                             }
                             // (The credits are taken with the car's change, so a scene cut short costs nothing.)
                             g_scene = {};
                             g_scene.phase = WorkScene::Phase::Opening;
                             g_scene.runtime = rtp;
                             g_scene.mod = mod;
                             g_scene.action = action;
                             start_page(*rtp, kScenePage);
                             return Value{};
                         });
            return Value{};
        });
        rt.queue_function(runner, {}, "gtauto lua confirm");
        return true;
    }

    if (!action.message.empty()) open_notice(rt, action.message);
    return true;
}

} // namespace gt4r::menu
