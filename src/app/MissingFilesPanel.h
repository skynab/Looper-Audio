#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/ProjectFiles.h"

namespace looper
{
/** Lists the files a project can't find, and asks where they went. The owner
    does the looking, and hands back what is still missing. */
class MissingFilesPanel final : public juce::Component,
                                private juce::ListBoxModel
{
public:
    std::function<void()>                        onFindInFolder;
    std::function<void(const std::string& path)> onLocate;

    MissingFilesPanel()
    {
        message_.setJustificationType(juce::Justification::topLeft);
        addAndMakeVisible(message_);

        list_.setModel(this);
        list_.setRowHeight(38);
        addAndMakeVisible(list_);

        findButton_.setButtonText("Search a Folder...");
        findButton_.setTooltip("Look for all of them in a folder and everything beneath it");
        findButton_.onClick = [this] { if (onFindInFolder) onFindInFolder(); };
        addAndMakeVisible(findButton_);

        locateButton_.setButtonText("Locate Selected...");
        locateButton_.setTooltip("Point out one file; others that were beside it are found too");
        locateButton_.onClick = [this] { locate(list_.getSelectedRow()); };
        addAndMakeVisible(locateButton_);

        setFiles({});
        setSize(560, 380);
    }

    void setFiles(std::vector<projectfiles::MissingFile> files)
    {
        files_ = std::move(files);
        message_.setText(files_.empty()
                             ? juce::String("Every file has been found. Save the project to keep it that way.")
                             : juce::String((int) files_.size()) + (files_.size() == 1 ? " file" : " files")
                                   + " this project uses can't be found. Their clips are silent until they are.",
                         juce::dontSendNotification);
        list_.updateContent();
        if (! files_.empty() && list_.getSelectedRow() < 0)
            list_.selectRow(0);
        findButton_.setEnabled(! files_.empty());
        locateButton_.setEnabled(! files_.empty());
        list_.repaint();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(12);
        message_.setBounds(area.removeFromTop(40));
        auto buttons = area.removeFromBottom(28);
        area.removeFromBottom(10);
        findButton_.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2 - 4));
        buttons.removeFromLeft(8);
        locateButton_.setBounds(buttons);
        list_.setBounds(area);
    }

private:
    int getNumRows() override { return (int) files_.size(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (row < 0 || row >= (int) files_.size())
            return;

        const auto& file = files_[(size_t) row];
        if (selected)
            g.fillAll(juce::Colours::white.withAlpha(0.12f));

        juce::StringArray tracks;
        for (const auto& name : file.tracks)
            tracks.add(juce::String::fromUTF8(name.c_str()));

        auto area = juce::Rectangle<int>(0, 0, width, height).reduced(8, 3);
        g.setColour(juce::Colours::white.withAlpha(0.9f));
        g.setFont(juce::FontOptions(14.0f));
        g.drawText(juce::String::fromUTF8(model::fileNameOf(file.path).c_str()) + "   -   " + tracks.joinIntoString(", "),
                   area.removeFromTop(height / 2 - 2), juce::Justification::centredLeft);
        g.setColour(juce::Colours::white.withAlpha(0.5f));
        g.setFont(juce::FontOptions(11.0f));
        g.drawText(juce::String::fromUTF8(file.path.c_str()), area, juce::Justification::centredLeft);
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override { locate(row); }

    void locate(int row)
    {
        if (row >= 0 && row < (int) files_.size() && onLocate)
            onLocate(std::string(files_[(size_t) row].path)); // a copy: the answer replaces the list
    }

    std::vector<projectfiles::MissingFile> files_;
    juce::Label                            message_;
    juce::ListBox                          list_;
    juce::TextButton                       findButton_, locateButton_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MissingFilesPanel)
};

} // namespace looper
