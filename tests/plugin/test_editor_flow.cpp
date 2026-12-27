// Editor flow (listening check after 36-03): the stem separation method is
// picked on the first screen before Prepare Stems, the stems screen offers a
// clear way to separate again with another method, and Save proposes the
// rendered file's name instead of the Music folder's.

#include <catch2/catch_test_macros.hpp>

#include "ScreenEmpty.h"
#include "ScreenRender.h"
#include "ScreenStemsReady.h"

#include "TestHelpers.h"

#include <functional>

namespace {

template <typename T>
T* find_child(juce::Component& root, const juce::String& id)
{
    for (auto* c : root.getChildren()) {
        if (auto* t = dynamic_cast<T*>(c); t && c->getComponentID() == id) return t;
        if (auto* deeper = find_child<T>(*c, id)) return deeper;
    }
    return nullptr;
}

juce::Button* find_button(juce::Component& root, const juce::String& text)
{
    for (auto* c : root.getChildren()) {
        if (auto* b = dynamic_cast<juce::Button*>(c); b && b->getButtonText() == text) return b;
        if (auto* deeper = find_button(*c, text)) return deeper;
    }
    return nullptr;
}

ScreenContext context_with_separators()
{
    ScreenContext ctx;
    ctx.separators = { { "algorithmic", "Fast split (FFT)" }, { "demucs", "Demucs ML (higher quality)" } };
    ctx.selected_separator_idx = 0;
    return ctx;
}

} // namespace

TEST_CASE("UI: the separation method is picked on the first screen", "[editor][flow]")
{
    REQUIRE_DISPLAY();
    auto ctx = context_with_separators();
    ScreenEmpty screen(ctx, {}, [] {});
    screen.setSize(960, 520);
    screen.onEnter();
    auto* picker = find_child<juce::ComboBox>(screen, "separator_picker");
    REQUIRE(picker != nullptr);
    CHECK(picker->isVisible());
    CHECK(picker->getNumItems() == 2);
    CHECK(picker->getSelectedItemIndex() == 0);
    picker->setSelectedItemIndex(1, juce::sendNotificationSync);
    CHECK(ctx.selected_separator_idx == 1);
}

TEST_CASE("UI: the stems screen separates again with another method", "[editor][flow]")
{
    REQUIRE_DISPLAY();
    auto ctx = context_with_separators();
    ctx.stems.valid = true;
    ctx.stems.separator_id = "algorithmic";
    ScreenId went = ScreenId::StemsReady;
    ctx.navigate = [&](ScreenId id) { went = id; };
    ScreenStemsReady screen(ctx);
    screen.setSize(960, 520);
    screen.onEnter();

    auto* picker = find_child<juce::ComboBox>(screen, "separator_picker");
    auto* again  = find_button(screen, "Separate again");
    REQUIRE(picker != nullptr);
    REQUIRE(again != nullptr);
    CHECK(picker->getSelectedItemIndex() == 0);   // the method that made these stems
    CHECK_FALSE(again->isEnabled());               // same method: nothing to redo

    picker->setSelectedItemIndex(1, juce::sendNotificationSync);
    CHECK(ctx.selected_separator_idx == 1);
    CHECK(again->isEnabled());
    again->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    CHECK(went == ScreenId::Separating);
}

TEST_CASE("UI: Save proposes the rendered file's name", "[editor][flow]")
{
    const auto music = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("ar_save_test");
    music.createDirectory();
    const juce::File rendered("/tmp/jobs/output/song_remix.wav");

    CHECK(save_target::initial_file(rendered, music) == music.getChildFile("song_remix.wav"));
    CHECK(save_target::initial_file(juce::File(), music).getFileName() == "remix.wav");

    // A folder picked as the target gets the default name; a name without an
    // extension gets .wav; a typed name is kept.
    CHECK(save_target::resolve(music, rendered) == music.getChildFile("song_remix.wav"));
    CHECK(save_target::resolve(music.getChildFile("my mix"), rendered) == music.getChildFile("my mix.wav"));
    CHECK(save_target::resolve(music.getChildFile("my mix.wav"), rendered) == music.getChildFile("my mix.wav"));
    music.deleteRecursively();
}
