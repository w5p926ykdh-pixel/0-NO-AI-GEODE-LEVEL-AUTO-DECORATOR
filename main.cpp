#include <Geode/Geode.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using namespace geode::prelude;

// ---------------------------------------------------------------------------
// STYLE TABLE - edit the object IDs here to tune each style.
// Invalid IDs are skipped automatically at runtime (see validIds()).
// Only use NON-hazard decoration IDs.
// ---------------------------------------------------------------------------
static std::vector<int> rawIdsFor(std::string const& style) {
    if (style == "Spooky") return {18, 19, 20, 21};
    if (style == "Cosmic") return {1764, 1765, 1766};
    if (style == "Neon")   return {1006, 1007, 1008};
    return {18, 19, 20}; // Clean
}

// Blocks that trigger decoration when placed.
static bool isBlock(int id) {
    return id == 1 || id == 2 || id == 3 || id == 4 || id == 40;
}

// Keep only IDs that exist in this GD version.
static std::vector<int> validIds(std::string const& style) {
    std::vector<int> out;
    for (int id : rawIdsFor(style)) {
        auto frame = ObjectToolbox::sharedState()->intKeyToFrame(id);
        if (!std::string_view(frame).empty()) out.push_back(id);
    }
    return out;
}

static uint32_t hashPos(CCPoint p) {
    uint32_t x = static_cast<uint32_t>(static_cast<int>(p.x));
    uint32_t y = static_cast<uint32_t>(static_cast<int>(p.y));
    uint32_t h = x * 73856093u ^ y * 19349663u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h;
}

static bool g_busy = false; // prevents our own createObject calls from recursing

static void decorateAround(LevelEditorLayer* lel, GameObject* base) {
    if (!lel || !base || g_busy) return;

    auto style = Mod::get()->getSettingValue<std::string>("style");
    int density = static_cast<int>(Mod::get()->getSettingValue<int64_t>("density"));
    auto ids = validIds(style);
    if (ids.empty()) return;

    auto pos = base->getPosition();
    uint32_t h = hashPos(pos);
    if (static_cast<int>(h % 100) >= density) return;

    int id = ids[(h >> 8) % ids.size()];
    float dx = (static_cast<int>((h >> 16) % 3) - 1) * 15.f;
    float dy = 30.f; // sit on top of the block

    g_busy = true;
    lel->createObject(id, pos + ccp(dx, dy), false);
    g_busy = false;
}

static void decorateAll(LevelEditorLayer* lel) {
    if (!lel || !lel->m_objects) return;
    std::vector<GameObject*> blocks;
    for (auto obj : CCArrayExt<GameObject*>(lel->m_objects)) {
        if (obj && isBlock(obj->m_objectID)) blocks.push_back(obj);
    }
    for (auto b : blocks) decorateAround(lel, b);
    FLAlertLayer::create("Auto Decorator",
        fmt::format("Checked {} blocks.", blocks.size()), "OK")->show();
}

// Real-time: decorate whenever the user places a block.
class $modify(DecoLayer, LevelEditorLayer) {
    GameObject* createObject(int id, CCPoint pos, bool undo) {
        auto obj = LevelEditorLayer::createObject(id, pos, undo);
        if (obj && !g_busy && isBlock(id) &&
            Mod::get()->getSettingValue<bool>("realtime")) {
            decorateAround(this, obj);
        }
        return obj;
    }
};

// Menu: buttons on the editor pause screen.
class $modify(DecoPause, EditorPauseLayer) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorPauseLayer::init(lel)) return false;

        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setPosition({win.width - 70.f, 70.f});
        menu->setLayout(ColumnLayout::create()->setAxisReverse(true));

        auto styleBtn = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("Deco Style"), [](CCObject*) {
                openSettingsPopup(Mod::get(), false);
            });
        auto allBtn = CCMenuItemExt::createSpriteExtra(
            ButtonSprite::create("Decorate All"), [this](CCObject*) {
                decorateAll(m_editorLayer);
            });

        menu->addChild(allBtn);
        menu->addChild(styleBtn);
        menu->updateLayout();
        this->addChild(menu);
        return true;
    }
};
