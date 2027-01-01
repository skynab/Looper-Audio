// Part of MainComponent: bouncing the song and its stems.

#include "app/MainComponentShared.h"

#include "app/ExportAudioDialog.h"
#include "app/OfflineRenderJob.h"
#include "app/RenderProgress.h"
#include "app/StemNaming.h"

#include <vector>

namespace looper
{
/** Extra beats rendered past the last clip when bouncing, so reverb and delay
    tails decay into the file instead of being chopped off at the final beat.
    Two bars at 4/4 — comfortably longer than the master reverb's tail at its
    largest room size. */
static constexpr double kBounceTailBeats = 8.0;

void MainComponent::exportAudioDialog()
{
    // Checked now, not when the project was opened: a drive can be unplugged.
    updateMissingFiles();
    if (! missingFiles_.empty())
        showError(juce::String((int) missingFiles_.size())
                  + " file(s) are missing, and will be silent in the export - see File > Missing Files");

    const double deviceRate = engine_.sampleRate() > 0.0 ? engine_.sampleRate() : 48000.0;

    app::ExportAudioDialog::show(this, deviceRate,
        [self = juce::Component::SafePointer<MainComponent>(this)](engine::ExportOptions options)
        {
            if (self != nullptr)
                self->exportProject(options);
        });
}

/** One file an export will write: what to render, and how to write it. */
struct MainComponent::ExportTask
{
    juce::File                                   file;
    engine::AudioEngine::OfflineRenderOptions    render;
    engine::ExportOptions                        write;
    juce::String                                 label; // shown in the progress window
};

void MainComponent::exportProject(const engine::ExportOptions& options)
{
    if (renderJob_ != nullptr)
    {
        showError("An export is already running");
        return;
    }

    const auto extension = engine::extensionFor(options.format);

    chooser_ = std::make_unique<juce::FileChooser>("Export " + extension.toUpperCase(),
                                                   juce::File{}, "*." + extension);
    const auto flags = juce::FileBrowserComponent::saveMode
                     | juce::FileBrowserComponent::canSelectFiles
                     | juce::FileBrowserComponent::warnAboutOverwriting;

    chooser_->launchAsync(flags, [this, options, extension](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File{})
            return;

        file = file.withFileExtension(extension);

        bool       folderFailed = false;
        const auto tasks        = buildExportTasks(file, options, folderFailed);

        if (folderFailed)
        {
            showError("Export failed (could not create the stems folder)");
            return;
        }

        if (tasks.empty())
        {
            showError("Nothing to export — every track is muted or silenced by a solo");
            return;
        }

        startExport(tasks, file);
    });
}

/**
    Every file the export will write, decided up front on the message thread.

    Built as a list rather than worked out as it goes because the rendering
    happens on a background thread, and that thread must not reach into the
    document or the UI. Everything it needs — files, render options, track
    names — is captured by value here.
*/
std::vector<MainComponent::ExportTask>
MainComponent::buildExportTasks(const juce::File& masterFile,
                                const engine::ExportOptions& options,
                                bool& folderFailed)
{
    std::vector<ExportTask> tasks;

    // A tail past the last clip so reverb and delay decay into the file rather
    // than being cut off mid-ring at the final beat. Shared by the mix and
    // every stem, so they all come out the same length and line up when
    // dropped into another session.
    const double lengthBeats = songEndBeats() + kBounceTailBeats;

    if (engine::writesMasterMix(options.contents))
    {
        ExportTask task;
        task.file  = masterFile;
        task.write = options;
        task.label = "master mix";
        // Everything the mix contains, rendered by the mixer itself — see
        // AudioEngine::renderOffline, and the comment there for why an export
        // calling the mixer rather than copying it is the whole design.
        task.render.lengthBeats = lengthBeats;
        task.render.sampleRate  = options.sampleRate;
        tasks.push_back(std::move(task));
    }

    if (! engine::writesStems(options.contents))
        return tasks;

    const auto folder = app::stemFolderFor(masterFile);
    if (! folder.createDirectory())
    {
        folderFailed = true;
        return {};
    }

    const auto& song      = history_.current();
    const auto  extension = engine::extensionFor(options.format);
    const int   trackCount = juce::jmin((int) song.tracks.size(), engine_.maxTracks());

    for (int i = 0; i < trackCount; ++i)
    {
        // Which tracks get a stem is the engine's rule, not a second copy of
        // it here — see AudioEngine::trackContributesToMix.
        if (! engine_.trackContributesToMix(i))
            continue;

        ExportTask task;
        // Numbered by the track's position in the song, not by how many stems
        // have been written — so the file names line up with the tracks on
        // screen even when a muted track in the middle has been skipped.
        task.file  = folder.getChildFile(
            app::stemFileName(i + 1, song.tracks[(size_t) i].name, extension));
        task.write = options;
        task.label = juce::String(song.tracks[(size_t) i].name);

        task.render.lengthBeats    = lengthBeats;
        task.render.sampleRate     = options.sampleRate;
        task.render.soloTrack      = i;
        task.render.applyMasterBus = false; // stems are pre-master — see OfflineRenderOptions

        tasks.push_back(std::move(task));
    }

    return tasks;
}

/** Runs @p tasks on a background thread behind a progress window. */
void MainComponent::startExport(const std::vector<ExportTask>& tasks, const juce::File& masterFile)
{
    struct Result
    {
        int  written  = 0;
        int  stems    = 0;
        bool anyFailure = false;
    };

    auto result = std::make_shared<Result>();

    // The engine belongs to the render thread for the duration — see the guard
    // in timerCallback, and note that pump() frees retired audio objects.
    offlineRenderInProgress_ = true;

    auto work = [this, tasks, result](app::OfflineRenderJob& job)
    {
        const int count = (int) tasks.size();

        for (int i = 0; i < count; ++i)
        {
            if (job.shouldAbort())
                return;

            auto task = tasks[(size_t) i];
            const auto label = task.label;

            task.render.onProgress = [&job, i, count, label](double fraction)
            {
                job.report(app::overallProgress(i, count, fraction),
                           "Rendering " + label + "  (" + juce::String(i + 1)
                               + " of " + juce::String(count) + ")");
                return ! job.shouldAbort();
            };

            const auto buffer = engine_.renderOffline(task.render);

            // Empty means cancelled, or nothing to render. Either way there is
            // no file worth writing — see OfflineRenderOptions::onProgress for
            // why a cancelled render deliberately returns nothing rather than
            // a partial buffer.
            if (buffer.getNumSamples() == 0)
                continue;

            if (engine::writeAudioFile(task.file, buffer, task.write))
            {
                ++result->written;
                if (task.render.soloTrack >= 0)
                    ++result->stems;
            }
            else
            {
                result->anyFailure = true;
            }
        }
    };

    auto onFinished = [self = juce::Component::SafePointer<MainComponent>(this),
                       result, masterFile](bool cancelled)
    {
        if (self == nullptr)
            return;

        self->offlineRenderInProgress_ = false;
        self->renderJob_.reset();

        // Device changes were ignored while the render owned the engine, so
        // this catches up on any that happened — headphones plugged in
        // mid-export are still plugged in now.
        self->handleAudioDeviceChange();

        // Cancelling keeps whatever was already written rather than deleting
        // it: those files are complete, and throwing away finished work
        // because the *next* one was interrupted would be its own surprise.
        if (cancelled)
        {
            self->showError("Export cancelled — " + juce::String(result->written)
                            + " file(s) written");
            return;
        }

        if (result->anyFailure)
        {
            self->showError("Exported with errors — " + juce::String(result->written)
                            + " file(s) written, some failed");
            return;
        }

        if (result->written == 0)
        {
            self->showError("Nothing was exported");
            return;
        }

        // The stem count is said plainly because it is the only place the
        // mute/solo rule becomes visible: stems are the tracks that sound in
        // the mix, so exporting with solo left on legitimately writes one.
        if (result->stems > 0)
            self->showStatus("Exported: " + masterFile.getFileName() + " + "
                             + juce::String(result->stems) + " stem(s)");
        else
            self->showStatus("Exported: " + masterFile.getFileName());
    };

    renderJob_ = app::OfflineRenderJob::launch("Exporting audio", std::move(work),
                                               std::move(onFinished));
}

} // namespace looper
