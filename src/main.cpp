#include <Geode/Geode.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// STYLE TEMPLATE
// The user decorates ONE block by hand, selects the block + its decoration and
// taps "Learn". "Apply" then copies that exact decoration onto every open side
// of every block in the level, rotated to face outward.
// ---------------------------------------------------------------------------
struct Tpl {
    bool valid = false;
    CCPoint anchor{0.f, 0.f};
    int side = 0;                    // learned side: 0 top, 1 right, 2 bottom, 3 left
    std::vector<std::string> objs;   // save-strings of the decoration objects
};
static Tpl g_tpl;
static bool g_loaded = false;
static bool g_busy = false;

static bool isBlock(GameObject* o) {
    return o && o->m_objectType == GameObjectType::Solid;
}

// ---- small string helpers -------------------------------------------------
static std::vector<std::string> split(std::string const& s, char d) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == d) { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

static std::string join(std::vector<std::string> const& v, char d) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += d;
        out += v[i];
    }
    return out;
}

static CCPoint readXY(std::string const& str) {
    auto t = split(str, ',');
    CCPoint p{0.f, 0.f};
    for (size_t i = 0; i + 1 < t.size(); i += 2) {
        if (t[i] == "2") p.x = static_cast<float>(std::atof(t[i + 1].c_str()));
        else if (t[i] == "3") p.y = static_cast<float>(std::atof(t[i + 1].c_str()));
    }
    return p;
}

// Rewrite x (key 2), y (key 3) and add to rotation (key 6) of an object string.
static std::string moveObj(std::string const& str, float x, float y, float addRot) {
    auto t = split(str, ',');
    bool hasRot = false;
    for (size_t i = 0; i + 1 < t.size(); i += 2) {
        if (t[i] == "2") t[i + 1] = fmt::format("{}", x);
        else if (t[i] == "3") t[i + 1] = fmt::format("{}", y);
        else if (t[i] == "6") {
            float r = static_cast<float>(std::atof(t[i + 1].c_str())) + addRot;
            r = std::fmod(r, 360.f);
            if (r < 0.f) r += 360.f;
            t[i + 1] = fmt::format("{}", r);
            hasRot = true;
        }
    }
    if (!hasRot && addRot != 0.f) {
        t.push_back("6");
        t.push_back(fmt::format("{}", addRot));
    }
    return join(t, ',');
}

// ---- saving / loading the learned style ------------------------------------
static void saveTpl() {
    std::string out = fmt::format("{},{},{}", g_tpl.anchor.x, g_tpl.anchor.y, g_tpl.side);
    for (auto const& o : g_tpl.objs) out += "\n" + o;
    Mod::get()->setSavedValue<std::string>("style-template", out);
}

static void loadTpl() {
    if (g_loaded) return;
    g_loaded = true;
    auto data = Mod::get()->getSavedValue<std::string>("style-template", "");
    if (data.empty()) return;
    auto lines = split(data, '\n');
    if (lines.size() < 2) return;
    auto h = split(lines[0], ',');
    if (h.size() < 3) return;
    g_tpl.anchor = ccp(static_cast<float>(std::atof(h[0].c_str())),
                       static_cast<float>(std::atof(h[1].c_str())));
    g_tpl.side = std::atoi(h[2].c_str()) & 3;
    g_tpl.objs.assign(lines.begin() + 1, lines.end());
    g_tpl.valid = !g_tpl.objs.empty();
}

// ---- level helpers ---------------------------------------------------------
using Grid = std::unordered_set<int64_t>;
static int64_t cellKey(CCPoint p) {
    int64_t cx = static_cast<int64_t>(std::lround(p.x / 30.f));
    int64_t cy = static_cast<int64_t>(std::lround(p.y / 30.f));
    return (cx << 32) ^ (cy & 0xffffffffLL);
}
static Grid buildGrid(LevelEditorLayer* lel) {
    Grid g;
    if (!lel || !lel->m_objects) return g;
    for (auto obj : CCArrayExt<GameObject*>(lel->m_objects)) {
        if (isBlock(obj)) g.insert(cellKey(obj->getPosition()));
    }
    return g;
}

static uint32_t hashPos(CCPoint p, int salt) {
    uint32_t x = static_cast<uint32_t>(static_cast<int>(p.x));
    uint32_t y = static_cast<uint32_t>(static_cast<int>(p.y));
    uint32_t h = x * 73856093u ^ y * 19349663u ^ static_cast<uint32_t>(salt) * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h;
}

static std::vector<GameObject*> selectedObjects(LevelEditorLayer* lel) {
    std::vector<GameObject*> v;
    auto ui = lel ? lel->m_editorUI : nullptr;
    if (!ui) return v;
    if (auto arr = ui->getSelectedObjects()) {
        for (auto o : CCArrayExt<GameObject*>(arr)) {
            if (o) v.push_back(o);
        }
    }
    if (v.empty() && ui->m_selectedObject) v.push_back(ui->m_selectedObject);
    return v;
}

// ---- LEARN -----------------------------------------------------------------
static std::string learnStyle(LevelEditorLayer* lel) {
    auto sel = selectedObjects(lel);
    GameObject* anchor = nullptr;
    for (auto o : sel) {
        if (isBlock(o)) { anchor = o; break; }
    }
    if (!anchor) {
        return "Select ONE block together with the decoration around it, then tap Learn.";
    }

    Tpl t;
    t.anchor = anchor->getPosition();
    float sx = 0.f, sy = 0.f;
    int n = 0;
    for (auto o : sel) {
        if (isBlock(o)) continue;                          // blocks are not copied
        if (typeinfo_cast<EffectGameObject*>(o)) continue; // triggers are not copied
        std::string s = o->getSaveString(lel);
        while (!s.empty() && (s.back() == ';' || s.back() == '\n')) s.pop_back();
        if (s.empty()) continue;
        t.objs.push_back(s);
        auto p = o->getPosition();
        sx += p.x - t.anchor.x;
        sy += p.y - t.anchor.y;
        ++n;
    }
    if (n == 0) {
        return "No decoration found. Select the block AND the decoration objects around it.";
    }

    // Which side of the block did you decorate?
    float cx = sx / n, cy = sy / n;
    if (std::fabs(cy) >= std::fabs(cx)) t.side = cy >= 0.f ? 0 : 2;
    else t.side = cx >= 0.f ? 1 : 3;
    t.valid = true;

    g_tpl = t;
    g_loaded = true;
    saveTpl();

    static const char* names[4] = {"top", "right", "bottom", "left"};
    return fmt::format("Learned {} decoration objects on the {} side of the block.", n, names[t.side]);
}

// ---- APPLY -----------------------------------------------------------------
// Returns number of block sides decorated.
static int applyToBlock(LevelEditorLayer* lel, GameObject* block, Grid const& grid) {
    if (!g_tpl.valid || !block) return 0;

    int density = static_cast<int>(Mod::get()->getSettingValue<int64_t>("density"));
    bool learnedOnly = Mod::get()->getSettingValue<bool>("learned-side-only");

    struct Dir { float dx, dy; };
    static const Dir dirs[4] = {{0.f, 30.f}, {30.f, 0.f}, {0.f, -30.f}, {-30.f, 0.f}};

    auto p = block->getPosition();
    int done = 0;
    g_busy = true;
    for (int s = 0; s < 4; ++s) {
        if (learnedOnly && s != g_tpl.side) continue;
        if (grid.count(cellKey(p + ccp(dirs[s].dx, dirs[s].dy)))) continue; // not open
        if (static_cast<int>(hashPos(p, s + 1) % 100) >= density) continue;

        float theta = static_cast<float>(((s - g_tpl.side + 4) % 4) * 90);
        float rad = theta * 3.14159265f / 180.f;
        float c = std::cos(rad), sn = std::sin(rad);

        std::string all;
        for (auto const& o : g_tpl.objs) {
            auto q = readXY(o);
            float dx = q.x - g_tpl.anchor.x;
            float dy = q.y - g_tpl.anchor.y;
            // clockwise rotation (Geometry Dash rotation is clockwise)
            float rx = dx * c + dy * sn;
            float ry = -dx * sn + dy * c;
            all += moveObj(o, p.x + rx, p.y + ry, theta) + ";";
        }
        lel->createObjectsFromString(all, true, true);
        ++done;
    }
    g_busy = false;
    return done;
}

static std::string applyAll(LevelEditorLayer* lel) {
    loadTpl();
    if (!g_tpl.valid) {
        return "Nothing learned yet. Decorate one block by hand, select it with its decoration, and tap Learn first.";
    }
    auto grid = buildGrid(lel);
    std::vector<GameObject*> blocks;
    for (auto obj : CCArrayExt<GameObject*>(lel->m_objects)) {
        if (isBlock(obj)) blocks.push_back(obj);
    }
    int sides = 0;
    for (auto b : blocks) sides += applyToBlock(lel, b, grid);
    return fmt::format("Blocks: {}\nSides decorated: {}\nUse the editor's undo if you don't like it.",
                       blocks.size(), sides);
}

// ---- real-time: decorate each block you place ------------------------------
class $modify(DecoLayer, LevelEditorLayer) {
    GameObject* createObject(int id, CCPoint pos, bool undo) {
        auto obj = LevelEditorLayer::createObject(id, pos, undo);
        if (obj && !g_busy && isBlock(obj) &&
            Mod::get()->getSettingValue<bool>("realtime")) {
            loadTpl();
            if (g_tpl.valid) {
                auto grid = buildGrid(this);
                applyToBlock(this, obj, grid);
            }
        }
        return obj;
    }
};

// ---- menu: three small round buttons on the editor pause screen -------------
static CCMenuItemSpriteExtra* makeBtn(char const* text, std::function<void()> cb) {
    auto label = CCLabelBMFont::create(text, "bigFont.fnt");
    label->setScale(0.5f);
    auto spr = CircleButtonSprite::create(label, CircleBaseColor::Green, CircleBaseSize::Medium);
    spr->setScale(0.8f);
    return CCMenuItemExt::createSpriteExtra(spr, [cb](CCObject*) { cb(); });
}

class $modify(DecoPause, EditorPauseLayer) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorPauseLayer::init(lel)) return false;

        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("auto-decorator-menu"_spr);
        menu->setPosition({win.width - 36.f, 36.f});

        auto learn = makeBtn("Learn", [this]() {
            FLAlertLayer::create("Auto Decorator", learnStyle(m_editorLayer), "OK")->show();
        });
        auto apply = makeBtn("Apply", [this]() {
            FLAlertLayer::create("Auto Decorator", applyAll(m_editorLayer), "OK")->show();
        });
        auto opts = makeBtn("Set", []() {
            openSettingsPopup(Mod::get(), false);
        });

        learn->setPosition({0.f, 100.f});
        apply->setPosition({0.f, 50.f});
        opts->setPosition({0.f, 0.f});
        menu->addChild(learn);
        menu->addChild(apply);
        menu->addChild(opts);
        this->addChild(menu);
        return true;
    }
};
