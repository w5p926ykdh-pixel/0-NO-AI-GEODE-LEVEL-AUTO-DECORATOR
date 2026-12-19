#include <Geode/Geode.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_set>
#include <cmath>
#include <vector>

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// SAFE DECORATION POOL
// Instead of guessing object IDs, the mod scans the game's objects once and
// keeps ONLY real decorations (never triggers, hazards, portals or solids).
// ---------------------------------------------------------------------------
struct PoolInfo { int scanned = 0, frames = 0, effects = 0, decos = 0; };
static PoolInfo g_pool;

// Test the object through the editor itself (fully initialised), then remove it.
static bool isSafeDeco(LevelEditorLayer* lel, int id, bool count = false) {
    auto frame = ObjectToolbox::sharedState()->intKeyToFrame(id);
    if (count) g_pool.scanned++;
    if (std::string_view(frame).empty()) return false;
    if (count) g_pool.frames++;
    auto obj = lel->createObject(id, ccp(-5000.f, -5000.f), false);
    if (!obj) return false;
    bool ok = true;
    if (typeinfo_cast<EffectGameObject*>(obj)) {
        ok = false;
        if (count) g_pool.effects++;
    } else if (obj->m_objectType != GameObjectType::Decoration) {
        ok = false;
    }
    lel->removeObject(obj, true);
    if (ok && count) g_pool.decos++;
    return ok;
}

static bool g_busy = false; // prevents our own createObject calls from recursing

static std::vector<int> const& decoPool(LevelEditorLayer* lel) {
    static std::vector<int> pool;
    static bool built = false;
    if (!built && lel) {
        built = true;
        g_busy = true;
        for (int id = 1; id <= 1500; ++id) {
            if (isSafeDeco(lel, id, true)) pool.push_back(id);
        }
        g_busy = false;
    }
    return pool;
}

static std::vector<int> parseCustom(LevelEditorLayer* lel, std::string const& text) {
    std::vector<int> out;
    std::string cur;
    g_busy = true;
    for (char c : text + ",") {
        if (c >= '0' && c <= '9') cur += c;
        else if (!cur.empty()) {
            int id = std::atoi(cur.c_str());
            if (isSafeDeco(lel, id)) out.push_back(id);
            cur.clear();
        }
    }
    g_busy = false;
    return out;
}

// Anything solid counts as a block (covers every block style, not just IDs 1-4).
static bool isBlock(GameObject* obj) {
    return obj && obj->m_objectType == GameObjectType::Solid;
}

static std::vector<int> validIds(LevelEditorLayer* lel, std::string const& style) {
    if (style == "Custom") {
        return parseCustom(lel, Mod::get()->getSettingValue<std::string>("custom-ids"));
    }
    auto const& pool = decoPool(lel);
    if (pool.empty()) return {};
    // Each style uses a different quarter of the safe pool.
    size_t q = std::max<size_t>(1, pool.size() / 4);
    size_t idx = style == "Spooky" ? 1 : style == "Cosmic" ? 2 : style == "Neon" ? 3 : 0;
    size_t b = std::min(idx * q, pool.size() - 1);
    size_t e = (idx == 3) ? pool.size() : std::min(b + q, pool.size());
    return std::vector<int>(pool.begin() + b, pool.begin() + e);
}

static uint32_t hashPos(CCPoint p, int salt = 0) {
    uint32_t x = static_cast<uint32_t>(static_cast<int>(p.x));
    uint32_t y = static_cast<uint32_t>(static_cast<int>(p.y));
    uint32_t h = x * 73856093u ^ y * 19349663u ^ static_cast<uint32_t>(salt) * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h;
}

struct Stats { int placed = 0, rejected = 0, skipped = 0; };
static Stats g_stats;

// Grid of block positions so we know which sides of a block are exposed.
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

// Which of the level's own colour channels each style uses
// (1004 = Object, 1005 = Player 1, 1006 = Player 2, 1007 = Light BG).
static short blockChannel(std::string const& style) {
    if (style == "Spooky") return 1006;
    if (style == "Cosmic") return 1005;
    if (style == "Neon")   return 1005;
    return 1004;
}
static short accentChannel(std::string const& style) {
    if (style == "Spooky") return 1005;
    if (style == "Cosmic") return 1006;
    if (style == "Neon")   return 1006;
    return 1005;
}

static void decorateAround(LevelEditorLayer* lel, GameObject* base, Grid const& grid) {
    if (!lel || !base || g_busy) return;

    auto style = Mod::get()->getSettingValue<std::string>("style");
    int density = static_cast<int>(Mod::get()->getSettingValue<int64_t>("density"));
    bool recolor = Mod::get()->getSettingValue<bool>("recolor-blocks");
    auto ids = validIds(lel, style);

    // 1) Edit the block itself.
    if (recolor) base->updateCustomColorType(blockChannel(style));

    if (ids.empty()) return;

    // 2) Decorate every EXPOSED side of the block, facing outward.
    struct Side { float dx, dy, rot; };
    static const Side sides[4] = {
        {0.f,  30.f,   0.f},  // top
        {30.f,  0.f,  90.f},  // right
        {0.f, -30.f, 180.f},  // bottom
        {-30.f, 0.f, 270.f},  // left
    };

    auto pos = base->getPosition();
    g_busy = true;
    for (int i = 0; i < 4; ++i) {
        CCPoint np = pos + ccp(sides[i].dx, sides[i].dy);
        if (grid.count(cellKey(np))) { g_stats.skipped++; continue; } // neighbour block here

        uint32_t h = hashPos(pos, i + 1);
        // top edges get decorated a bit more often than the others
        int chance = (i == 0) ? std::min(100, density + 20) : density;
        if (static_cast<int>(h % 100) >= chance) { g_stats.skipped++; continue; }

        int id = ids[(h >> 8) % ids.size()];
        auto deco = lel->createObject(id, np, false);
        if (!deco) continue;
        if (typeinfo_cast<EffectGameObject*>(deco) ||
            deco->m_objectType != GameObjectType::Decoration) {
            lel->removeObject(deco, true); // never leave triggers or hazards behind
            g_stats.rejected++;
            continue;
        }
        g_stats.placed++;
        deco->setRotation(sides[i].rot);
        if (recolor) deco->updateCustomColorType(accentChannel(style));
    }
    g_busy = false;
}

static void decorateAll(LevelEditorLayer* lel) {
    if (!lel || !lel->m_objects) return;
    auto grid = buildGrid(lel);
    std::vector<GameObject*> blocks;
    for (auto obj : CCArrayExt<GameObject*>(lel->m_objects)) {
        if (isBlock(obj)) blocks.push_back(obj);
    }
    g_stats = Stats{};
    for (auto b : blocks) decorateAround(lel, b, grid);
    auto style = Mod::get()->getSettingValue<std::string>("style");
    FLAlertLayer::create("Auto Decorator",
        fmt::format("Blocks: {}  Usable decos: {}\nPlaced: {}  Rejected: {}  Skipped: {}\nScanned IDs: {}  With art: {}  Triggers: {}  Decorations: {}",
            blocks.size(), validIds(lel, style).size(), g_stats.placed, g_stats.rejected, g_stats.skipped,
            g_pool.scanned, g_pool.frames, g_pool.effects, g_pool.decos),
        "OK")->show();
}

// Real-time: decorate whenever the user places a block.
class $modify(DecoLayer, LevelEditorLayer) {
    GameObject* createObject(int id, CCPoint pos, bool undo) {
        auto obj = LevelEditorLayer::createObject(id, pos, undo);
        if (obj && !g_busy && isBlock(obj) &&
            Mod::get()->getSettingValue<bool>("realtime")) {
            auto grid = buildGrid(this);
            decorateAround(this, obj, grid);
        }
        return obj;
    }
};

// Menu: one small round button on the editor pause screen.
class $modify(DecoPause, EditorPauseLayer) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorPauseLayer::init(lel)) return false;

        auto win = CCDirector::get()->getWinSize();

        CCSprite* icon = CCSprite::createWithSpriteFrameName("GJ_paintBtn_001.png");
        CCNode* spr = nullptr;
        if (icon) {
            spr = CircleButtonSprite::create(icon, CircleBaseColor::Green, CircleBaseSize::Medium);
        } else {
            spr = ButtonSprite::create("Deco", 40, true, "bigFont.fnt", "GJ_button_01.png", 30.f, 0.6f);
        }

        auto btn = CCMenuItemExt::createSpriteExtra(spr, [this](CCObject*) {
            auto style = Mod::get()->getSettingValue<std::string>("style");
            createQuickPopup(
                "Auto Decorator",
                fmt::format("Style: <cy>{}</c>\nDecorate every block in this level?", style),
                "Settings", "Decorate",
                [this](FLAlertLayer*, bool decorate) {
                    if (decorate) decorateAll(m_editorLayer);
                    else openSettingsPopup(Mod::get(), false);
                }
            );
        });
        btn->setID("decorate-button"_spr);

        auto menu = CCMenu::create();
        menu->setID("decorate-menu"_spr);
        menu->addChild(btn);
        menu->setPosition({win.width - 38.f, 38.f});
        this->addChild(menu);
        return true;
    }
};
