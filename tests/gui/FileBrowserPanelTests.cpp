#include <catch2/catch_test_macros.hpp>

#include <juce_audio_utils/juce_audio_utils.h>

#include "app/FileBrowserPanel.h"

using namespace looper;

namespace
{
/** Opens the delete question for a real file, answers it with the button
    labelled @p label, and reports whether the file is still there. */
bool fileSurvives(const juce::String& label)
{
    juce::ScopedJuceInitialiser_GUI juce;
    const auto file = juce::File::createTempFile("delete-me");
    REQUIRE(file.replaceWithText("x"));

    {
        FileBrowserPanel panel;
        panel.confirmAndDelete(file);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(200); // it opens asynchronously

        auto* dialog = dynamic_cast<juce::AlertWindow*>(
            juce::ModalComponentManager::getInstance()->getModalComponent(0));
        REQUIRE(dialog != nullptr);

        juce::Button* button = nullptr;
        for (auto* child : dialog->getChildren())
            if (auto* candidate = dynamic_cast<juce::Button*>(child))
                if (candidate->getButtonText() == label)
                    button = candidate;
        REQUIRE(button != nullptr);

        button->triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
        REQUIRE(juce::ModalComponentManager::getInstance()->getNumModalComponents() == 0);
    }

    const bool survived = file.existsAsFile();
    file.deleteFile();
    return survived;
}
}

TEST_CASE("Cancelling the delete question keeps the file", "[filebrowser]")
{
    REQUIRE(fileSurvives("Cancel"));
}

TEST_CASE("Confirming the delete question deletes the file", "[filebrowser]")
{
    REQUIRE_FALSE(fileSurvives("Delete"));
}
