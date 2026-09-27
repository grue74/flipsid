// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/ui/engine_controls.h>

#include <algorithm>

namespace flipsid::ui {

EngineControls engineControls(const EngineSettings& settings, std::span<const ChipModel> playing)
{
    const EngineCaps caps = engineCaps(settings.engine);
    EngineControls controls;
    controls.fastSampling = caps.fastSampling;
    controls.dither = caps.dither;
    controls.filterCurves = caps.filterCurves;
    controls.combinedWaveforms = caps.combinedWaveforms;
    controls.filterBias = caps.bias;
    controls.filterTuning = settings.filter;

    switch (settings.chip) {
    case ChipModel::Mos6581:
        controls.uses6581 = true;
        controls.uses8580 = false;
        break;
    case ChipModel::Mos8580:
        controls.uses6581 = false;
        controls.uses8580 = true;
        break;
    case ChipModel::Auto:
        // Right after a switch to Auto the playing chips may still be the forced ones
        // for a moment; that corrects itself when the switch is heard.
        if (!playing.empty()) {
            controls.uses6581 = std::ranges::find(playing, ChipModel::Mos6581) != playing.end();
            controls.uses8580 = std::ranges::find(playing, ChipModel::Mos8580) != playing.end();
        }
        break;
    }
    return controls;
}

EngineSettings toggledEngine(EngineSettings settings)
{
    settings.engine = settings.engine == Engine::ReSidFp ? Engine::ReSid : Engine::ReSidFp;
    return settings;
}

bool applySliderValue(EngineSettings& settings, ChipModel model, double ChipValues::*field,
                      float value)
{
    ChipValues values = chipValues(settings, model);
    if (value == static_cast<float>(values.*field)) {
        return false;
    }
    values.*field = value;
    editChipValues(settings, model, values);
    return true;
}

} // namespace flipsid::ui
