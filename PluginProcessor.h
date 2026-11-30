#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

// Vorsog: Reverse-Reverb-Riser.
// Idee: Ein rueckwaerts abklingender Rauschhall (Impulsantwort steigt zum Ende hin an)
// wird per Faltung auf das Signal gelegt. Das Original wird um die volle Laenge
// verzoegert, sodass der Peak der Impulsantwort genau auf das Wort faellt.
// Ergebnis: Ein "Sog", der VOR dem Wort anschwillt. Das Plugin meldet seine
// Latenz an den Host (Plugin-Delay-Compensation), FL Studio gleicht das aus.
class VorsogProcessor : public juce::AudioProcessor,
                        private juce::Timer
{
public:
    VorsogProcessor();
    ~VorsogProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Vorsog"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return maxSeconds; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    static constexpr double maxSeconds = 3.0;

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    void timerCallback() override;
    void rebuildImpulseResponse();

    std::atomic<float>* lengthParam    = nullptr;
    std::atomic<float>* characterParam = nullptr;
    std::atomic<float>* amountParam    = nullptr;
    std::atomic<float>* dryParam       = nullptr;

    juce::dsp::Convolution convolution;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> dryDelay;
    juce::AudioBuffer<float> wetBuffer;

    std::atomic<double> currentSampleRate { 44100.0 };
    std::atomic<bool> needsRebuild { true };
    float lastBuiltLength = -1.0f;
    int lastBuiltCharacter = -1;

    float prevAmount = 1.0f;
    float prevDryGain = 1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VorsogProcessor)
};
