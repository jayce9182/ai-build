#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/utils/web.hpp>
#include <Geode/ui/Popup.hpp>
#include <Geode/ui/TextInput.hpp>
#include <sstream>
#include <vector>
#include <regex>

using namespace geode::prelude;

static constexpr const char* SYSTEM_PROMPT = R"(
You are a Geometry Dash 2.2 level builder. Output ONLY a raw semicolon-separated Geometry Dash object string and NOTHING ELSE (no markdown, no backticks, no explanation).
Each object uses comma-separated key,value pairs separated by semicolons:
1,<id>,2,<x>,3,<y>,6,<rotation>,32,<scale>;
Common Object IDs:
- 1: standard solid block (30x30 units per grid square)
- 8: standard spike
- 39: small spike
- 103: medium spike
- 35: yellow jump pad
- 36: yellow jump orb
- 84: blue jump orb
- 141: pink jump orb
- 10: normal gravity portal, 11: flipped gravity portal
- 12: cube portal, 13: ship portal, 47: ball portal, 111: UFO portal, 660: wave portal, 745: robot portal, 1331: spider portal, 1933: swing portal
- 200: 0.5x speed, 201: 1x speed, 202: 2x speed, 203: 3x speed, 1334: 4x speed
- 88: small sawblade, 89: medium sawblade, 98: large sawblade
- 211: white 3D/glow line block, 503: glow strip, 1764: pulsing circle
Rules:
- Start coordinates near x=0, y=0 (1 grid block = 30 units; ground is y=15 for a block).
- Build cohesive, playable, detailed structures or block designs matching the user's request.
- Output ONLY the object string ending with a semicolon.
)";

static std::string sanitizeAndOffsetObjectString(std::string raw, CCPoint origin) {
    raw = std::regex_replace(raw, std::regex("```[a-zA-Z]*"), "");
    raw = std::regex_replace(raw, std::regex("```"), "");

    std::stringstream ss(raw);
    std::string segment;
    std::string result;

    float snapX = std::round(origin.x / 30.0f) * 30.0f;
    float snapY = std::round(origin.y / 30.0f) * 30.0f;

    while (std::getline(ss, segment, ';')) {
        segment.erase(0, segment.find_first_not_of(" \n\r\t"));
        if (segment.empty()) continue;
        segment.erase(segment.find_last_not_of(" \n\r\t") + 1);

        std::stringstream objStream(segment);
        std::string token;
        std::vector<std::string> parts;
        while (std::getline(objStream, token, ',')) {
            parts.push_back(token);
        }

        if (parts.size() < 2 || parts.size() % 2 != 0) continue;

        bool hasId = false;
        for (size_t i = 0; i + 1 < parts.size(); i += 2) {
            if (parts[i] == "1") hasId = true;
            if (parts[i] == "2") {
                float x = numFromString<float>(parts[i + 1]).unwrapOr(0.0f);
                parts[i + 1] = fmt::format("{:.2f}", x + snapX);
            } else if (parts[i] == "3") {
                float y = numFromString<float>(parts[i + 1]).unwrapOr(0.0f);
                parts[i + 1] = fmt::format("{:.2f}", y + snapY);
            }
        }

        if (!hasId) continue;

        for (size_t i = 0; i < parts.size(); ++i) {
            result += parts[i];
            if (i + 1 < parts.size()) result += ",";
        }
        result += ";";
    }

    return result;
}

class AILevelPromptPopup : public geode::Popup<EditorUI*> {
protected:
    EditorUI* m_editorUI = nullptr;
    TextInput* m_promptInput = nullptr;
    CCLabelBMFont* m_statusLabel = nullptr;
    CCMenuItemSpriteExtra* m_generateBtn = nullptr;
    EventListener<web::WebTask> m_webListener;
    bool m_isGenerating = false;

    bool setup(EditorUI* editorUI) override {
        m_editorUI = editorUI;
        this->setTitle("AI Level Builder");

        auto winSize = m_mainLayer->getContentSize();

        m_promptInput = TextInput::create(340.f, "Describe gameplay or block design (e.g. 3x wave spam)...");
        m_promptInput->setPosition({ winSize.width / 2.f, winSize.height / 2.f + 22.f });
        m_promptInput->setMaxCharCount(300);
        m_mainLayer->addChild(m_promptInput);

        m_statusLabel = CCLabelBMFont::create("Builds spawn at your current editor camera position.", "chatFont.fnt");
        m_statusLabel->setScale(0.65f);
        m_statusLabel->setColor({ 200, 220, 255 });
        m_statusLabel->setPosition({ winSize.width / 2.f, winSize.height / 2.f - 18.f });
        m_mainLayer->addChild(m_statusLabel);

        auto btnSpr = ButtonSprite::create("Build in Editor", "goldFont.fnt", "GJ_button_01.png", 0.85f);
        m_generateBtn = CCMenuItemSpriteExtra::create(
            btnSpr, this, menu_selector(AILevelPromptPopup::onGenerate)
        );
        m_generateBtn->setPosition({ winSize.width / 2.f, 36.f });
        m_buttonMenu->addChild(m_generateBtn);

        m_webListener.bind([this](web::WebTask::Event* e) {
            if (web::WebResponse* res = e->getValue()) {
                m_isGenerating = false;
                m_generateBtn->setEnabled(true);

                if (!res->ok()) {
                    m_statusLabel->setString(fmt::format("API Error ({}): Check key/URL in Mod Settings", res->code()).c_str());
                    m_statusLabel->setColor({ 255, 110, 110 });
                    return;
                }

                auto jsonRes = res->json();
                if (!jsonRes) {
                    m_statusLabel->setString("Invalid JSON response from AI.");
                    m_statusLabel->setColor({ 255, 110, 110 });
                    return;
                }

                auto json = jsonRes.unwrap();
                std::string content = json["choices"][0]["message"]["content"].asString().unwrapOr("");
                if (content.empty()) {
                    m_statusLabel->setString("AI returned empty build data.");
                    m_statusLabel->setColor({ 255, 110, 110 });
                    return;
                }

                this->spawnObjectsInEditor(content);
            } else if (e->isCancelled()) {
                m_isGenerating = false;
                m_generateBtn->setEnabled(true);
                m_statusLabel->setString("Request cancelled.");
            }
        });

        return true;
    }

    void onGenerate(CCObject*) {
        if (m_isGenerating) return;

        std::string prompt = m_promptInput->getString();
        if (prompt.empty()) {
            m_statusLabel->setString("Enter a description first!");
            m_statusLabel->setColor({ 255, 180, 90 });
            return;
        }

        std::string apiKey = Mod::get()->getSettingValue<std::string>("api-key");
        std::string apiUrl = Mod::get()->getSettingValue<std::string>("api-url");
        std::string model = Mod::get()->getSettingValue<std::string>("model");

        if (apiKey.empty()) {
            m_statusLabel->setString("Set your API Key in Geode Mod Settings first!");
            m_statusLabel->setColor({ 255, 110, 110 });
            return;
        }

        if (apiUrl == "https://openrouter.ai" || apiUrl == "https://openrouter.ai") {
            apiUrl = "https://openrouter.ai";
        }

        m_isGenerating = true;
        m_generateBtn->setEnabled(false);
        m_statusLabel->setString("Generating GD objects...");
        m_statusLabel->setColor({ 140, 230, 160 });

        matjson::Value body = matjson::makeObject({
            { "model", model },
            { "temperature", 0.4 },
            { "messages", matjson::Value::array({
                matjson::makeObject({ { "role", "system" }, { "content", SYSTEM_PROMPT } }),
                matjson::makeObject({ { "role", "user" }, { "content", prompt } })
            }) }
        });

        auto req = web::WebRequest();
        req.header("Content-Type", "application/json");
        req.header("Authorization", fmt::format("Bearer {}", apiKey));
        req.header("HTTP-Referer", "https://geode-sdk.org");
        req.header("X-Title", "GD AI Level Builder");
        req.bodyJSON(body);

        m_webListener.setFilter(req.post(apiUrl));
    }

    void spawnObjectsInEditor(const std::string& rawObjectStr) {
        if (!m_editorUI || !m_editorUI->m_editorLayer) return;

        auto editorLayer = m_editorUI->m_editorLayer;
        auto objectLayer = editorLayer->m_objectLayer;

        auto winSize = CCDirector::sharedDirector()->getWinSize();
        CCPoint worldCenter = objectLayer->convertToNodeSpace(winSize / 2.f);

        std::string finalStr = sanitizeAndOffsetObjectString(rawObjectStr, worldCenter);
        if (finalStr.empty()) {
            m_statusLabel->setString("AI output had no valid GD objects. Try again!");
            m_statusLabel->setColor({ 255, 110, 110 });
            return;
        }

        CCArray* createdObjs = editorLayer->createObjectsFromString(finalStr.c_str(), true, true);
        if (createdObjs && createdObjs->count() > 0) {
            m_editorUI->selectObjects(createdObjs, true);
            m_editorUI->updateButtons();
            Notification::create(
                fmt::format("Spawned {} AI objects!", createdObjs->count()),
                NotificationIcon::Success
            )->show();
            this->onClose(nullptr);
        } else {
            m_statusLabel->setString("Failed to parse generated objects.");
            m_statusLabel->setColor({ 255, 110, 110 });
        }
    }

public:
    static AILevelPromptPopup* create(EditorUI* editorUI) {
        auto ret = new AILevelPromptPopup();
        if (ret && ret->initAnchored(390.f, 185.f, editorUI)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

class $modify(AILevelEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editorLayer) {
        if (!EditorUI::init(editorLayer)) return false;

        if (auto menu = this->getChildByID("editor-buttons-menu")) {
            auto spr = CircleButtonSprite::createWithSpriteFrameName(
                "edit_eMoveBtn_001.png", 1.f, CircleBaseColor::Blue, CircleBaseSize::Small
            );
            auto label = CCLabelBMFont::create("AI", "bigFont.fnt");
label->setScale(0.45f);
label->setPosition(spr->getContentSize() / 2.f);
spr->addChild(label);
auto aiBtn = CCMenuItemSpriteExtra::create(
spr, this, menu_selector(AILevelEditorUI::onOpenAIBuilder)
);
aiBtn->setID("ai-level-builder-btn"_spr);
menu->addChild(aiBtn);
menu->updateLayout();
}
return true;
}
void onOpenAIBuilder(CCObject*) {
AILevelPromptPopup::create(this)->show();
}
};
