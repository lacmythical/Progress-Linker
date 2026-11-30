#include <Geode/Geode.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/GameLevelManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/LevelManagerDelegate.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/modify/LevelBrowserLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/Label.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <vector>

using namespace geode::prelude;

class LinkProgressPopup;

namespace {
constexpr const char* PAIRS_KEY = "linked-level-pairs";
constexpr const char* LEGACY_FIRST_ID_KEY = "linked-level-a";
constexpr const char* LEGACY_SECOND_ID_KEY = "linked-level-b";
bool allowPauseQuit = false;

struct LinkedLevelPair {
    std::string name;
    int firstId = 0;
    int secondId = 0;
};

struct LinkFormDraft {
    std::string name;
    std::string firstId;
    std::string secondId;
    int selectedIndex = -1;
};

LinkFormDraft& linkFormDraft() {
    static LinkFormDraft draft;
    return draft;
}

std::vector<LinkedLevelPair> loadLinkedPairs() {
    auto mod = Mod::get();
    std::vector<LinkedLevelPair> pairs;

    if (mod->hasSavedValue(PAIRS_KEY)) {
        auto saved = mod->getSavedValue<matjson::Value>(PAIRS_KEY);
        if (!saved.isArray()) {
            log::warn("Saved linked level pairs are not a JSON array");
            return pairs;
        }

        auto entries = saved.asArray();
        if (!entries) {
            log::warn("Could not read saved linked level pairs");
            return pairs;
        }

        for (auto const& entry : entries.unwrap()) {
            auto name = entry["name"].asString().unwrapOrDefault();
            auto firstId = entry["firstId"].asInt().unwrapOr(0);
            auto secondId = entry["secondId"].asInt().unwrapOr(0);
            if (name.empty() || firstId <= 0 || secondId <= 0 || firstId == secondId) {
                log::warn("Skipping invalid saved linked level pair");
                continue;
            }
            pairs.push_back({ std::move(name), static_cast<int>(firstId), static_cast<int>(secondId) });
        }
        return pairs;
    }

    int firstId = mod->getSavedValue<int>(LEGACY_FIRST_ID_KEY, 0);
    int secondId = mod->getSavedValue<int>(LEGACY_SECOND_ID_KEY, 0);
    if (firstId > 0 && secondId > 0 && firstId != secondId) {
        pairs.push_back({ "Linked Pair", firstId, secondId });
        mod->setSavedValue(LEGACY_FIRST_ID_KEY, 0);
        mod->setSavedValue(LEGACY_SECOND_ID_KEY, 0);
        log::info("Migrated the existing linked level pair");
    }
    return pairs;
}

std::vector<LinkedLevelPair>& linkedPairs() {
    static std::vector<LinkedLevelPair> pairs = loadLinkedPairs();
    return pairs;
}

void saveLinkedPairs() {
    auto serialized = matjson::Value::array();
    for (auto const& pair : linkedPairs()) {
        auto entry = matjson::Value::object();
        entry["name"] = pair.name;
        entry["firstId"] = pair.firstId;
        entry["secondId"] = pair.secondId;
        serialized.push(std::move(entry));
    }
    Mod::get()->setSavedValue(PAIRS_KEY, serialized);
}

std::string lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

std::string normalizedLevelName(std::string const& name) {
    std::string normalized;
    for (unsigned char ch : name) {
        if (std::isalnum(ch) || ch >= 0x80) {
            normalized.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    return normalized;
}

bool levelNamesDifferSignificantly(std::string const& first, std::string const& second) {
    auto left = normalizedLevelName(first);
    auto right = normalizedLevelName(second);
    if (left.empty() || right.empty()) return false;

    std::vector<size_t> previous(right.size() + 1);
    std::vector<size_t> current(right.size() + 1);
    for (size_t column = 0; column <= right.size(); column++) {
        previous[column] = column;
    }

    for (size_t row = 1; row <= left.size(); row++) {
        current[0] = row;
        for (size_t column = 1; column <= right.size(); column++) {
            auto substitutionCost = left[row - 1] == right[column - 1] ? 0u : 1u;
            current[column] = std::min({
                previous[column] + 1,
                current[column - 1] + 1,
                previous[column - 1] + substitutionCost
            });
        }
        std::swap(previous, current);
    }

    auto longestName = std::max(left.size(), right.size());
    return previous[right.size()] * 100 > longestName * 40;
}

std::string shortPairName(std::string const& name) {
    constexpr size_t maxLength = 22;
    if (name.size() <= maxLength) return name;
    return name.substr(0, maxLength - 3) + "...";
}

bool parseLevelId(std::string const& text, int& id) {
    if (text.empty()) return false;
    char* end = nullptr;
    long parsed = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') return false;
    if (parsed <= 0 || parsed > 2147483647L) return false;
    id = static_cast<int>(parsed);
    return true;
}

int normalPercent(GJGameLevel* level) {
    return level ? level->m_normalPercent.value() : 0;
}

int linkedTargetId(int levelId) {
    for (auto const& pair : linkedPairs()) {
        if (levelId == pair.firstId) return pair.secondId;
        if (levelId == pair.secondId) return pair.firstId;
    }
    return 0;
}

void setNormalPercent(GJGameLevel* level, int percent) {
    if (!level) return;
    level->m_normalPercent = std::clamp(percent, 0, 100);
    level->m_newNormalPercent2 = std::clamp(percent, 0, 100);
    level->m_orbCompletion = std::clamp(percent, 0, 100);
}

void syncLinkedProgress(GJGameLevel* changedLevel) {
    if (!changedLevel) return;
    int changedId = changedLevel->m_levelID;
    int targetId = linkedTargetId(changedId);
    if (targetId <= 0) return;

    auto gsm = GameLevelManager::get();
    if (!gsm) return;

    GJGameLevel* targetLevel = gsm->getSavedLevel(targetId);
    if (!targetLevel) return;

    int percent = std::max(normalPercent(changedLevel), normalPercent(targetLevel));
    setNormalPercent(changedLevel, percent);
    setNormalPercent(targetLevel, percent);
    gsm->saveLevel(changedLevel);
    gsm->saveLevel(targetLevel);
}
}

class LinkProgressPopup : public Popup, public LevelManagerDelegate {
protected:
    static constexpr int FIRST_LOOKUP_TAG = 1001;
    static constexpr int SECOND_LOOKUP_TAG = 1002;

    TextInput* m_firstInput = nullptr;
    TextInput* m_secondInput = nullptr;
    TextInput* m_nameInput = nullptr;
    TextInput* m_searchInput = nullptr;
    Label* m_firstInfo = nullptr;
    Label* m_secondInfo = nullptr;
    ScrollLayer* m_pairList = nullptr;
    CCMenuItemSpriteExtra* m_deleteButton = nullptr;
    CCMenuItemSpriteExtra* m_originalSuggestionButton = nullptr;
    CCMenuItemSpriteExtra* m_askModeButton = nullptr;
    CCMenuItemSpriteExtra* m_autoModeButton = nullptr;
    int m_selectedIndex = -1;
    int m_suggestedOriginalId = 0;
    int m_firstResolvedId = 0;
    int m_secondResolvedId = 0;
    std::string m_firstLevelName;
    std::string m_secondLevelName;
    std::string m_firstSearchKey;
    std::string m_secondSearchKey;
    bool m_pendingSave = false;
    bool m_confirmationOpen = false;

    ~LinkProgressPopup() override {
        this->clearLevelManagerDelegate();
    }

    void rememberFormDraft() {
        auto& draft = linkFormDraft();
        draft.name = m_nameInput ? m_nameInput->getString() : "";
        draft.firstId = m_firstInput ? m_firstInput->getString() : "";
        draft.secondId = m_secondInput ? m_secondInput->getString() : "";
        draft.selectedIndex = m_selectedIndex;
    }

    void restoreFormDraft() {
        auto& draft = linkFormDraft();
        m_nameInput->setString(draft.name);
        m_firstInput->setString(draft.firstId);
        m_secondInput->setString(draft.secondId);

        auto const& pairs = linkedPairs();
        if (draft.selectedIndex >= 0 &&
            static_cast<size_t>(draft.selectedIndex) < pairs.size()) {
            m_selectedIndex = draft.selectedIndex;
        } else {
            m_selectedIndex = -1;
        }
    }

    void clearLevelManagerDelegate() {
        auto manager = GameLevelManager::get();
        if (manager && manager->m_levelManagerDelegate == this) {
            manager->m_levelManagerDelegate = nullptr;
        }
    }

    void scheduleLookup(bool first) {
        auto tag = first ? FIRST_LOOKUP_TAG : SECOND_LOOKUP_TAG;
        this->stopActionByTag(tag);
        auto action = CCSequence::create(
            CCDelayTime::create(0.65f),
            CCCallFunc::create(
                this,
                first
                    ? callfunc_selector(LinkProgressPopup::lookupFirstId)
                    : callfunc_selector(LinkProgressPopup::lookupSecondId)
            ),
            nullptr
        );
        action->setTag(tag);
        this->runAction(action);
    }

    void lookupFirstId() {
        this->lookupLevel(true);
    }

    void lookupSecondId() {
        this->lookupLevel(false);
    }

    void clearOriginalSuggestion() {
        m_suggestedOriginalId = 0;
        if (m_originalSuggestionButton) {
            m_originalSuggestionButton->removeFromParentAndCleanup(true);
            m_originalSuggestionButton = nullptr;
        }
        if (m_secondInfo) m_secondInfo->setVisible(true);
    }

    void showOriginalSuggestion(int originalLevelId) {
        this->clearOriginalSuggestion();
        if (originalLevelId <= 0 || !m_secondInput ||
            !m_secondInput->getString().empty() || !m_buttonMenu) {
            return;
        }

        auto sprite = ButtonSprite::create(
            fmt::format("Use original ID: {}", originalLevelId).c_str(),
            "goldFont.fnt",
            "GJ_button_01.png",
            0.55f
        );
        m_originalSuggestionButton = CCMenuItemSpriteExtra::create(
            sprite,
            this,
            menu_selector(LinkProgressPopup::onUseOriginalSuggestion)
        );
        m_suggestedOriginalId = originalLevelId;
        m_secondInfo->setVisible(false);
        m_buttonMenu->addChildAtPosition(
            m_originalSuggestionButton,
            Anchor::Center,
            { -110.f, -94.f }
        );
    }

    void showLevelInfo(bool first, std::string text, int originalLevelId = 0) {
        auto label = first ? m_firstInfo : m_secondInfo;
        if (label) label->setText(std::move(text));
        if (first) this->showOriginalSuggestion(originalLevelId);
    }

    void setResolvedLevel(bool first, int id, std::string const& name) {
        auto& resolvedId = first ? m_firstResolvedId : m_secondResolvedId;
        auto& levelName = first ? m_firstLevelName : m_secondLevelName;
        resolvedId = id;
        levelName = name;
    }

    bool hasResolvedLevelNames(int firstId, int secondId) const {
        return m_firstResolvedId == firstId && m_secondResolvedId == secondId;
    }

    void savePair(std::string const& name, int firstId, int secondId) {
        auto& pairs = linkedPairs();
        LinkedLevelPair pair{ name, firstId, secondId };
        if (m_selectedIndex >= 0 && static_cast<size_t>(m_selectedIndex) < pairs.size()) {
            pairs[static_cast<size_t>(m_selectedIndex)] = std::move(pair);
        } else {
            pairs.push_back(std::move(pair));
            m_selectedIndex = static_cast<int>(pairs.size()) - 1;
        }
        saveLinkedPairs();
        m_deleteButton->setEnabled(true);
        this->refreshPairList();
        Notification::create("Level pair saved!", NotificationIcon::Success)->show();
    }

    void continuePendingSave() {
        if (!m_pendingSave) return;

        int firstId = 0;
        int secondId = 0;
        if (!parseLevelId(m_firstInput->getString(), firstId) ||
            !parseLevelId(m_secondInput->getString(), secondId)) {
            m_pendingSave = false;
            return;
        }
        if (!this->hasResolvedLevelNames(firstId, secondId)) return;

        m_pendingSave = false;
        this->onSave(nullptr);
    }

    void cancelPendingSave() {
        if (!m_pendingSave) return;
        m_pendingSave = false;
        FLAlertLayer::create(
            "Could Not Verify Levels",
            "The level names could not be checked. Make sure both level lookups finish, then try saving again.",
            "OK"
        )->show();
    }

    void refreshSyncModeButtons() {
        if (m_askModeButton) {
            m_askModeButton->removeFromParentAndCleanup(true);
            m_askModeButton = nullptr;
        }
        if (m_autoModeButton) {
            m_autoModeButton->removeFromParentAndCleanup(true);
            m_autoModeButton = nullptr;
        }

        bool askBeforeSync = Mod::get()->getSettingValue<bool>("ask-before-sync");
        auto askSprite = ButtonSprite::create(
            "Ask on exit",
            "goldFont.fnt",
            askBeforeSync ? "GJ_button_02.png" : "GJ_button_01.png",
            0.5f
        );
        m_askModeButton = CCMenuItemSpriteExtra::create(
            askSprite,
            this,
            menu_selector(LinkProgressPopup::onSelectAskMode)
        );
        m_buttonMenu->addChildAtPosition(m_askModeButton, Anchor::Center, { 63.f, -130.f });

        auto autoSprite = ButtonSprite::create(
            "Automatic",
            "goldFont.fnt",
            askBeforeSync ? "GJ_button_01.png" : "GJ_button_02.png",
            0.5f
        );
        m_autoModeButton = CCMenuItemSpriteExtra::create(
            autoSprite,
            this,
            menu_selector(LinkProgressPopup::onSelectAutoMode)
        );
        m_buttonMenu->addChildAtPosition(m_autoModeButton, Anchor::Center, { 157.f, -130.f });
    }

    void onSelectAskMode(CCObject*) {
        Mod::get()->setSettingValue<bool>("ask-before-sync", true);
        this->refreshSyncModeButtons();
    }

    void onSelectAutoMode(CCObject*) {
        Mod::get()->setSettingValue<bool>("ask-before-sync", false);
        this->refreshSyncModeButtons();
    }

    void onUseOriginalSuggestion(CCObject*) {
        if (m_suggestedOriginalId <= 0 || !m_secondInput) return;

        auto suggestedId = m_suggestedOriginalId;
        this->clearOriginalSuggestion();
        m_secondInput->setString(std::to_string(suggestedId));
        this->stopActionByTag(SECOND_LOOKUP_TAG);
        m_secondSearchKey.clear();
        this->lookupLevel(false);
    }

    void clearForm() {
        m_selectedIndex = -1;
        this->clearOriginalSuggestion();
        m_firstResolvedId = 0;
        m_secondResolvedId = 0;
        m_firstLevelName.clear();
        m_secondLevelName.clear();
        m_pendingSave = false;
        m_nameInput->setString("");
        m_firstInput->setString("");
        m_secondInput->setString("");
        m_firstInfo->setText("Enter a level ID");
        m_secondInfo->setText("Enter a level ID");
        m_firstSearchKey.clear();
        m_secondSearchKey.clear();
        m_deleteButton->setEnabled(false);
    }

    void refreshPairList() {
        m_pairList->m_contentLayer->removeAllChildrenWithCleanup(true);
        auto query = lowercase(m_searchInput->getString());
        auto const& pairs = linkedPairs();
        bool hasVisiblePairs = false;

        for (size_t index = 0; index < pairs.size(); index++) {
            auto const& pair = pairs[index];
            if (!query.empty() && lowercase(pair.name).find(query) == std::string::npos) {
                continue;
            }
            hasVisiblePairs = true;

            auto row = CCNode::create();
            row->setContentSize({ 180.f, 28.f });
            row->setAnchorPoint({ 0.5f, 0.5f });

            auto menu = CCMenu::create();
            menu->setContentSize({ 180.f, 28.f });
            menu->setAnchorPoint({ 0.f, 0.f });
            menu->setPosition(CCPointZero);

            auto sprite = ButtonSprite::create(
                shortPairName(pair.name).c_str(),
                "goldFont.fnt",
                static_cast<int>(index) == m_selectedIndex ? "GJ_button_02.png" : "GJ_button_01.png",
                0.55f
            );
            auto item = CCMenuItemSpriteExtra::create(
                sprite,
                this,
                menu_selector(LinkProgressPopup::onSelectPair)
            );
            item->setTag(static_cast<int>(index));
            item->setPosition({ 90.f, 14.f });
            menu->addChild(item);
            row->addChild(menu);
            m_pairList->m_contentLayer->addChild(row);
        }

        if (!hasVisiblePairs) {
            auto emptyLabel = Label::create(
                query.empty() ? "No linked pairs yet" : "No matching pairs",
                "bigFont.fnt"
            );
            emptyLabel->setScale(0.45f);
            m_pairList->m_contentLayer->addChild(emptyLabel);
        }

        m_pairList->m_contentLayer->updateLayout();
        m_pairList->scrollToTop();
    }

    void onSelectPair(CCObject* sender) {
        auto index = static_cast<CCNode*>(sender)->getTag();
        auto& pairs = linkedPairs();
        if (index < 0 || static_cast<size_t>(index) >= pairs.size()) return;

        m_selectedIndex = index;
        auto const& pair = pairs[static_cast<size_t>(index)];
        m_nameInput->setString(pair.name);
        m_firstInput->setString(std::to_string(pair.firstId));
        m_secondInput->setString(std::to_string(pair.secondId));
        m_deleteButton->setEnabled(true);
        this->lookupLevel(true);
        this->lookupLevel(false);
        this->refreshPairList();
    }

    void onNewPair(CCObject*) {
        this->clearForm();
        this->refreshPairList();
    }

    void onDeletePair(CCObject*) {
        auto& pairs = linkedPairs();
        if (m_selectedIndex < 0 || static_cast<size_t>(m_selectedIndex) >= pairs.size()) return;
        pairs.erase(pairs.begin() + m_selectedIndex);
        saveLinkedPairs();
        this->clearForm();
        this->refreshPairList();
    }

    void lookupLevel(bool first) {
        auto input = first ? m_firstInput : m_secondInput;
        auto info = first ? m_firstInfo : m_secondInfo;
        auto& requestKey = first ? m_firstSearchKey : m_secondSearchKey;
        auto& resolvedId = first ? m_firstResolvedId : m_secondResolvedId;
        auto& levelName = first ? m_firstLevelName : m_secondLevelName;
        requestKey.clear();
        resolvedId = 0;
        levelName.clear();
        if (first) this->clearOriginalSuggestion();

        int id = 0;
        if (!input || !parseLevelId(input->getString(), id)) {
            if (info) info->setText("Enter a valid level ID");
            this->cancelPendingSave();
            return;
        }

        auto manager = GameLevelManager::get();
        if (!manager) {
            if (info) info->setText("Level lookup is unavailable");
            this->cancelPendingSave();
            return;
        }

        if (auto level = manager->getSavedLevel(id)) {
            this->setResolvedLevel(first, id, level->m_levelName);
            this->showLevelInfo(
                first,
                fmt::format("{} by {}", level->m_levelName, level->m_creatorName),
                first ? level->m_originalLevel.value() : 0
            );
            return;
        }

        auto search = GJSearchObject::create(
            SearchType::Type19,
            fmt::format("{}&gameVersion=22", id)
        );
        if (!search) {
            if (info) info->setText("Could not search for this level");
            this->cancelPendingSave();
            return;
        }

        requestKey = search->getKey();
        if (info) info->setText("Searching online...");
        manager->m_levelManagerDelegate = this;
        manager->getOnlineLevels(search);
    }

    void handleLevelsFinished(CCArray* levels, char const* key) {
        if (!key) return;
        std::string receivedKey(key);
        bool first = receivedKey == m_firstSearchKey;
        bool second = receivedKey == m_secondSearchKey;
        if (!first && !second) return;

        int expectedID = 0;
        auto input = first ? m_firstInput : m_secondInput;
        auto info = first ? m_firstInfo : m_secondInfo;
        auto& requestKey = first ? m_firstSearchKey : m_secondSearchKey;
        requestKey.clear();

        if (!input || !parseLevelId(input->getString(), expectedID)) return;

        GJGameLevel* foundLevel = nullptr;
        if (levels) {
            for (unsigned int index = 0; index < levels->count(); index++) {
                auto level = static_cast<GJGameLevel*>(levels->objectAtIndex(index));
                if (level && level->m_levelID == expectedID) {
                    foundLevel = level;
                    break;
                }
            }
        }

        if (foundLevel) {
            this->setResolvedLevel(first, expectedID, foundLevel->m_levelName);
            this->showLevelInfo(
                first,
                fmt::format("{} by {}", foundLevel->m_levelName, foundLevel->m_creatorName),
                first ? foundLevel->m_originalLevel.value() : 0
            );
            this->continuePendingSave();
        } else if (info) {
            info->setText("Level not found");
            this->cancelPendingSave();
        }
    }

    void handleLevelsFailed(char const* key) {
        if (!key) return;
        std::string receivedKey(key);
        if (receivedKey == m_firstSearchKey) {
            m_firstSearchKey.clear();
            if (m_firstInfo) m_firstInfo->setText("Could not load level");
            this->cancelPendingSave();
        }
        if (receivedKey == m_secondSearchKey) {
            m_secondSearchKey.clear();
            if (m_secondInfo) m_secondInfo->setText("Could not load level");
            this->cancelPendingSave();
        }
    }

    bool init() override {
        if (!Popup::init(460.f, 300.f, "GJ_square01.png")) return false;
        setTitle("Link Level Progress");

        m_searchInput = TextInput::create(260.f, "Search pairs by name");
        m_searchInput->setCommonFilter(CommonFilter::Text);
        m_searchInput->setMaxCharCount(32);
        m_searchInput->setScale(0.75f);
        m_mainLayer->addChildAtPosition(m_searchInput, Anchor::Center, { 0.f, 98.f });
        m_searchInput->setCallback([this](std::string const&) {
            this->refreshPairList();
        });

        auto nameLabel = CCLabelBMFont::create("Pair name", "goldFont.fnt");
        nameLabel->setScale(0.55f);
        m_mainLayer->addChildAtPosition(nameLabel, Anchor::Center, { -110.f, 64.f });

        m_nameInput = TextInput::create(180.f, "Name this pair");
        m_nameInput->setCommonFilter(CommonFilter::Text);
        m_nameInput->setMaxCharCount(32);
        m_nameInput->setScale(0.75f);
        m_mainLayer->addChildAtPosition(m_nameInput, Anchor::Center, { -110.f, 42.f });

        auto firstLabel = CCLabelBMFont::create("First level ID", "goldFont.fnt");
        firstLabel->setScale(0.55f);
        m_mainLayer->addChildAtPosition(firstLabel, Anchor::Center, { -110.f, 12.f });

        m_firstInput = TextInput::create(150.f, "Level ID");
        m_firstInput->setCommonFilter(CommonFilter::Uint);
        m_firstInput->setMaxCharCount(10);
        m_firstInput->setScale(0.8f);
        m_mainLayer->addChildAtPosition(m_firstInput, Anchor::Center, { -110.f, -8.f });

        m_firstInfo = Label::create("Enter a level ID", "bigFont.fnt");
        m_firstInfo->setLimitLabelWidth(200.f, 0.4f, 0.3f);
        m_mainLayer->addChildAtPosition(m_firstInfo, Anchor::Center, { -110.f, -30.f });

        auto secondLabel = CCLabelBMFont::create("Second level ID", "goldFont.fnt");
        secondLabel->setScale(0.55f);
        m_mainLayer->addChildAtPosition(secondLabel, Anchor::Center, { -110.f, -52.f });

        m_secondInput = TextInput::create(150.f, "Level ID");
        m_secondInput->setCommonFilter(CommonFilter::Uint);
        m_secondInput->setMaxCharCount(10);
        m_secondInput->setScale(0.8f);
        m_mainLayer->addChildAtPosition(m_secondInput, Anchor::Center, { -110.f, -72.f });

        m_secondInfo = Label::create("Enter a level ID", "bigFont.fnt");
        m_secondInfo->setLimitLabelWidth(200.f, 0.4f, 0.3f);
        m_mainLayer->addChildAtPosition(m_secondInfo, Anchor::Center, { -110.f, -94.f });

        auto listLabel = CCLabelBMFont::create("Linked pairs", "goldFont.fnt");
        listLabel->setScale(0.55f);
        m_mainLayer->addChildAtPosition(listLabel, Anchor::Center, { 110.f, 64.f });

        m_pairList = ScrollLayer::create({ 190.f, 140.f });
        m_pairList->m_contentLayer->setLayout(ScrollLayer::createDefaultListLayout(2.f));
        m_mainLayer->addChildAtPosition(m_pairList, Anchor::Center, { 110.f, -25.f });

        this->restoreFormDraft();

        auto syncModeLabel = CCLabelBMFont::create("Sync mode", "goldFont.fnt");
        syncModeLabel->setScale(0.45f);
        m_mainLayer->addChildAtPosition(syncModeLabel, Anchor::Center, { 110.f, -108.f });

        m_firstInput->setCallback([this](std::string const&) {
            m_firstSearchKey.clear();
            m_firstResolvedId = 0;
            m_firstLevelName.clear();
            m_pendingSave = false;
            this->clearOriginalSuggestion();
            m_firstInfo->setText("Waiting for ID...");
            this->scheduleLookup(true);
        });
        m_secondInput->setCallback([this](std::string const&) {
            m_secondSearchKey.clear();
            m_secondResolvedId = 0;
            m_secondLevelName.clear();
            m_pendingSave = false;
            this->clearOriginalSuggestion();
            m_secondInfo->setText("Waiting for ID...");
            this->scheduleLookup(false);
        });

        auto saveSprite = ButtonSprite::create("Save", "goldFont.fnt", "GJ_button_01.png", 0.65f);
        auto saveButton = CCMenuItemSpriteExtra::create(
            saveSprite,
            this,
            menu_selector(LinkProgressPopup::onSave)
        );
        m_buttonMenu->addChildAtPosition(saveButton, Anchor::Center, { -165.f, -128.f });

        auto newSprite = ButtonSprite::create("New", "goldFont.fnt", "GJ_button_01.png", 0.65f);
        auto newButton = CCMenuItemSpriteExtra::create(
            newSprite,
            this,
            menu_selector(LinkProgressPopup::onNewPair)
        );
        m_buttonMenu->addChildAtPosition(newButton, Anchor::Center, { -100.f, -128.f });

        auto deleteSprite = ButtonSprite::create("Delete", "goldFont.fnt", "GJ_button_06.png", 0.65f);
        m_deleteButton = CCMenuItemSpriteExtra::create(
            deleteSprite,
            this,
            menu_selector(LinkProgressPopup::onDeletePair)
        );
        m_deleteButton->setEnabled(m_selectedIndex >= 0);
        m_buttonMenu->addChildAtPosition(m_deleteButton, Anchor::Center, { -35.f, -128.f });

        if (!m_firstInput->getString().empty()) this->lookupLevel(true);
        if (!m_secondInput->getString().empty()) this->lookupLevel(false);
        this->refreshSyncModeButtons();
        this->refreshPairList();
        return true;
    }

    void onSave(CCObject*) {
        auto name = m_nameInput->getString();
        if (name.empty() || std::all_of(name.begin(), name.end(), [](unsigned char ch) {
            return std::isspace(ch);
        })) {
            FLAlertLayer::create("Missing Name", "Enter a name for this pair.", "OK")->show();
            return;
        }

        int firstId = 0;
        int secondId = 0;
        if (!parseLevelId(m_firstInput->getString(), firstId) ||
            !parseLevelId(m_secondInput->getString(), secondId)) {
            FLAlertLayer::create(
                "Invalid Level IDs",
                "Enter two positive level IDs.",
                "OK"
            )->show();
            return;
        }
        if (firstId == secondId) {
            FLAlertLayer::create(
                "Invalid Pair",
                "Choose two different level IDs.",
                "OK"
            )->show();
            return;
        }

        auto& pairs = linkedPairs();
        auto normalizedName = lowercase(name);
        for (size_t index = 0; index < pairs.size(); index++) {
            if (static_cast<int>(index) == m_selectedIndex) continue;

            if (lowercase(pairs[index].name) == normalizedName) {
                FLAlertLayer::create("Name Already Used", "Choose a unique name for this pair.", "OK")->show();
                return;
            }

            if (pairs[index].firstId == firstId || pairs[index].secondId == firstId ||
                pairs[index].firstId == secondId || pairs[index].secondId == secondId) {
                FLAlertLayer::create(
                    "Level Already Linked",
                    "A level ID can only belong to one pair. Edit or delete the other pair first.",
                    "OK"
                )->show();
                return;
            }
        }

        if (!this->hasResolvedLevelNames(firstId, secondId)) {
            m_pendingSave = true;
            if (m_firstResolvedId != firstId) this->lookupLevel(true);
            if (m_secondResolvedId != secondId) this->lookupLevel(false);
            this->continuePendingSave();
            return;
        }

        if (levelNamesDifferSignificantly(m_firstLevelName, m_secondLevelName)) {
            if (m_confirmationOpen) return;
            m_confirmationOpen = true;
            auto popup = createQuickPopup(
                "Confirm Level Link",
                "The linked levels may be unrelated. Do you want to link them?",
                "No",
                "Yes",
                [this, name, firstId, secondId](FLAlertLayer*, bool shouldLink) {
                    m_confirmationOpen = false;
                    if (shouldLink) this->savePair(name, firstId, secondId);
                }
            );
            if (!popup) {
                m_confirmationOpen = false;
                log::error("Could not show the level name mismatch confirmation");
                FLAlertLayer::create(
                    "Could Not Confirm Link",
                    "The level names are very different. Please try saving again.",
                    "OK"
                )->show();
            }
            return;
        }

        this->savePair(name, firstId, secondId);
    }

    void onClose(CCObject* sender) override {
        this->rememberFormDraft();
        this->clearLevelManagerDelegate();
        Popup::onClose(sender);
    }

    void loadLevelsFinished(CCArray* levels, char const* key) override {
        this->handleLevelsFinished(levels, key);
    }

    void loadLevelsFinished(CCArray* levels, char const* key, int) override {
        this->handleLevelsFinished(levels, key);
    }

    void loadLevelsFailed(char const* key) override {
        this->handleLevelsFailed(key);
    }

    void loadLevelsFailed(char const* key, int) override {
        this->handleLevelsFailed(key);
    }

public:
    static LinkProgressPopup* create() {
        auto ret = new LinkProgressPopup();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(ProgressLinkMenuLayer, MenuLayer) {
    void onOpenProgressLinker(CCObject*) {
        LinkProgressPopup::create()->show();
    }

    bool init() {
        if (!MenuLayer::init()) return false;

        auto sprite = ButtonSprite::create(
            "Link",
            "goldFont.fnt",
            "GJ_button_01.png",
            0.8f
        );
        sprite->setScale(0.58f);

        auto button = CCMenuItemSpriteExtra::create(
            sprite,
            this,
            menu_selector(ProgressLinkMenuLayer::onOpenProgressLinker)
        );
        button->setID("progress-linker-button");

        auto winSize = CCDirector::get()->getWinSize();
        auto linkMenu = CCMenu::create();
        linkMenu->setID("progress-linker-menu");
        linkMenu->setPosition(CCPointZero);
        linkMenu->addChild(button);
        button->setPosition({ 55.f, winSize.height - 50.f });
        this->addChild(linkMenu, 100);
        return true;
    }
};

class $modify(ProgressLinkLevelBrowserLayer, LevelBrowserLayer) {
    void onOpenProgressLinker(CCObject*) {
        LinkProgressPopup::create()->show();
    }

    bool init(GJSearchObject* object) {
        if (!LevelBrowserLayer::init(object)) return false;

        auto sprite = ButtonSprite::create(
            "Link",
            "goldFont.fnt",
            "GJ_button_01.png",
            0.8f
        );
        sprite->setScale(0.58f);

        auto button = CCMenuItemSpriteExtra::create(
            sprite,
            this,
            menu_selector(ProgressLinkLevelBrowserLayer::onOpenProgressLinker)
        );
        button->setID("progress-linker-online-button");

        auto winSize = CCDirector::get()->getWinSize();
        auto linkMenu = CCMenu::create();
        linkMenu->setID("progress-linker-online-menu");
        linkMenu->setPosition(CCPointZero);
        linkMenu->addChild(button);
        button->setPosition({ winSize.width - 55.f, winSize.height - 50.f });
        this->addChild(linkMenu, 100);
        return true;
    }
};

class $modify(ProgressLinkPlayLayer, PlayLayer) {
    void updateProgressbar() {
        PlayLayer::updateProgressbar();
        if (!Mod::get()->getSettingValue<bool>("ask-before-sync")) {
            syncLinkedProgress(m_level);
        }
    }
};

class $modify(ProgressLinkPauseLayer, PauseLayer) {
    void onQuit(CCObject* sender) {
        if (allowPauseQuit) {
            PauseLayer::onQuit(sender);
            return;
        }

        auto playLayer = PlayLayer::get();
        auto level = playLayer ? playLayer->m_level : nullptr;
        bool askBeforeSync = Mod::get()->getSettingValue<bool>("ask-before-sync");
        int levelId = level ? level->m_levelID : 0;

        if (askBeforeSync && linkedTargetId(levelId) > 0) {
            auto popup = createQuickPopup(
                "Sync progress?",
                "Do you want to sync this level's progress to its linked level before exiting?",
                "No",
                "Yes",
                [this, sender, playLayer](FLAlertLayer*, bool shouldSync) {
                    if (shouldSync && playLayer) {
                        syncLinkedProgress(playLayer->m_level);
                    }
                    allowPauseQuit = true;
                    this->PauseLayer::onQuit(sender);
                    allowPauseQuit = false;
                }
            );
            if (popup) return;

            log::error("Could not show the sync confirmation popup; exiting without sync");
            PauseLayer::onQuit(sender);
            return;
        }

        if (!askBeforeSync) {
            syncLinkedProgress(level);
        }
        PauseLayer::onQuit(sender);
    }
};
