#import "Browser.h"
#include <cmath>

namespace {
constexpr double hertzPerKhz = 1000;
constexpr CGFloat sliderHeight = 76, bandFontSize = 10, bandInset = 8;
double roundGain(double db) {
    constexpr double stepsPerDb = 10;
    return std::round(db * stepsPerDb) / stepsPerDb;
}
constexpr double anchors[] = {60, 250, 1000, 4000, 16000};
constexpr double curves[][std::size(anchors)] = {{0, 0, 0, 0, 0},    {6, 3, 0, 0, 0},  {0, 0, 0, 3, 6},
                                                 {-3, -1, 3, 4, -1}, {5, 2, -2, 2, 4}, {3, 1, -1, 2, 3}};
api::EqualizerGains gainsFor(const mc_equalizer_state &state, size_t preset) {
    api::EqualizerGains gains;
    for (size_t i = 0; i < gains.size(); ++i) {
        double hz = std::clamp(double(state.bands[i].frequency), *std::begin(anchors), *std::rbegin(anchors));
        auto hi = std::lower_bound(anchors + 1, std::end(anchors), hz) - anchors;
        double fraction = std::log(hz / anchors[hi - 1]) / std::log(anchors[hi] / anchors[hi - 1]);
        gains[i] = roundGain(curves[preset][hi - 1] + fraction * (curves[preset][hi] - curves[preset][hi - 1]));
    }
    return gains;
}
} // namespace
@implementation Browser (Equalizer)
- (void)showEqualizer:(id)sender {
    if (equalizer) {
        equalizer = nil;
        [self updateEqualizerPane];
        eqReadouts = nil;
        eqSliders = nil;
        eqEnabled = nil;
        eqPreset = nil;
        equalizerListener.UnregisterListener();
        return;
    }
    auto state = api::ReadEqualizer(*core);
    if (!state) {
        [self presentError:@"Equalizer unavailable"];
        return;
    }
    eqEnabled = [NSButton checkboxWithTitle:@"Enable equalizer" target:self action:@selector(enableEq:)];
    eqPreset = [NSPopUpButton new];
    [eqPreset
        addItemsWithTitles:@[ @"Custom", @"Flat", @"Bass Boost", @"Treble Boost", @"Vocal", @"Rock", @"Jazz" ]];
    [eqPreset itemAtIndex:0].enabled = NO;
    eqPreset.target = self;
    eqPreset.action = @selector(selectPreset:);
    eqPreset.controlSize = NSControlSizeSmall;
    NSStackView *controls = [NSStackView stackViewWithViews:@[ eqEnabled, eqPreset ]];
    NSStackView *bands = [NSStackView new];
    bands.distribution = NSStackViewDistributionFillEqually;
    bands.spacing = 0;
    NSMutableArray *sliders = [NSMutableArray array], *labels = [NSMutableArray array];
    for (size_t i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
        auto hz = state->bands[i].frequency;
        NSTextField *frequency = [NSTextField
            labelWithString:hz >= hertzPerKhz ? [NSString stringWithFormat:@"%.2gk", hz / hertzPerKhz]
                                              : [NSString stringWithFormat:@"%u", hz]];
        NSSlider *slider = [NSSlider sliderWithValue:0
                                            minValue:-appkit::maxGainDb
                                            maxValue:appkit::maxGainDb
                                              target:self
                                              action:@selector(gain:)];
        slider.vertical = YES;
        slider.tag = i;
        slider.continuous = YES;
        slider.controlSize = NSControlSizeSmall;
        [slider.heightAnchor constraintEqualToConstant:sliderHeight].active = YES;
        slider.toolTip = [NSString stringWithFormat:@"%u Hz gain (dB)", hz];
        [slider setAccessibilityLabel:slider.toolTip];
        NSTextField *readout = [NSTextField labelWithString:@"0.0"];
        readout.font = frequency.font = [NSFont monospacedDigitSystemFontOfSize:bandFontSize
                                                                         weight:NSFontWeightRegular];
        NSStackView *column = [NSStackView stackViewWithViews:@[ readout, slider, frequency ]];
        column.orientation = NSUserInterfaceLayoutOrientationVertical;
        column.spacing = 1;
        [bands addArrangedSubview:column];
        [sliders addObject:slider];
        [labels addObject:readout];
    }
    eqSliders = sliders;
    eqReadouts = labels;
    equalizer = [NSStackView stackViewWithViews:@[ controls, bands ]];
    equalizer.orientation = NSUserInterfaceLayoutOrientationVertical;
    equalizer.spacing = 3;
    equalizer.edgeInsets = NSEdgeInsetsMake(4, 8, 4, 8);
    [bands.widthAnchor constraintEqualToAnchor:equalizer.widthAnchor constant:-2 * bandInset].active = YES;
    [self updateEqualizerPane];
    try {
        equalizerListener = api::RegisterEqualizerListener(*core, [owner = (__bridge void *)self](const mc_equalizer_event &) {
            [(__bridge Browser *)owner refreshEqualizer];
        });
    } catch (const std::exception &error) {
        [self presentError:Text(error.what())];
    }
    [self refreshEqualizer];
}
- (void)refreshEqualizer {
    if (!equalizer || closing) {
        return;
    }
    auto state = api::ReadEqualizer(*core);
    if (!state) {
        return;
    }
    eqEnabled.state = state->enabled;
    api::EqualizerGains current;
    for (size_t i = 0; i < current.size(); ++i) {
        current[i] = state->bands[i].gain;
        eqSliders[i].doubleValue = current[i];
        eqReadouts[i].stringValue = [NSString stringWithFormat:@"%.1f", current[i]];
    }
    NSInteger match = 0;
    for (size_t i = 0; i < std::size(curves); ++i) {
        if (current == gainsFor(*state, i)) {
            match = i + 1;
            break;
        }
    }
    [eqPreset selectItemAtIndex:match];
}
- (void)selectPreset:(NSPopUpButton *)sender {
    auto state = api::ReadEqualizer(*core);
    NSInteger index = sender.indexOfSelectedItem - 1;
    if (state && index >= 0 && index < (NSInteger)std::size(curves)) {
        [self report:api::SetEqualizerGains(*core, gainsFor(*state, index))];
    }
}
- (void)enableEq:(NSButton *)button {
    [self report:api::SetEqualizerEnabled(*core, button.state == NSControlStateValueOn)];
}
- (void)gain:(NSSlider *)slider {
    api::EqualizerGains gains;
    for (size_t i = 0; i < gains.size(); ++i) {
        gains[i] = roundGain(eqSliders[i].doubleValue);
    }
    [self report:api::SetEqualizerGains(*core, gains)];
}
@end
