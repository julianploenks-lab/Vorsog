#include "PluginProcessor.h"

VorsogProcessor::VorsogProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    lengthParam    = apvts.getRawParameterValue ("length");
    characterParam = apvts.getRawParameterValue ("character");
    amountParam    = apvts.getRawParameterValue ("amount");
    dryParam       = apvts.getRawParameterValue ("dry");

    startTimerHz (20);
}

VorsogProcessor::~VorsogProcessor()
{
    stopTimer();
}

juce::AudioProcessorValueTreeState::ParameterLayout VorsogProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { "length", 1 }, "Laenge",
        NormalisableRange<float> (0.2f, (float) maxSeconds, 0.01f, 0.6f), 1.0f,
        AudioParameterFloatAttributes().withLabel ("s")));

    layout.add (std::make_unique<AudioParameterChoice> (
        ParameterID { "character", 1 }, "Charakter",
        StringArray { "Klassisch", "Dunkel", "Hell", "Telefon" }, 0));

    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { "amount", 1 }, "Sog",
        NormalisableRange<float> (0.0f, 2.0f, 0.01f), 1.0f));

    layout.add (std::make_unique<AudioParameterBool> (
        ParameterID { "dry", 1 }, "Original", true));

    return layout;
}

bool VorsogProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainInputChannelSet()  == juce::AudioChannelSet::stereo();
}

void VorsogProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;

    juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) samplesPerBlock, 2 };

    const int maxSamples = (int) std::round (maxSeconds * sampleRate);

    convolution.prepare (spec);

    dryDelay.setMaximumDelayInSamples (maxSamples + 1);
    dryDelay.prepare (spec);
    dryDelay.reset();
    dryDelay.setDelay ((float) maxSamples);

    wetBuffer.setSize (2, juce::jmax (1, samplesPerBlock));

    // Feste Latenz = maximale Laenge. Die Impulsantwort ist immer so lang,
    // kuerzere Einstellungen werden vorne mit Nullen aufgefuellt.
    setLatencySamples (maxSamples);

    prevAmount = amountParam->load();
    prevDryGain = dryParam->load() > 0.5f ? 1.0f : 0.0f;

    needsRebuild = true;
}

void VorsogProcessor::timerCallback()
{
    const float len = lengthParam->load();
    const int ch = (int) characterParam->load();

    if (needsRebuild.exchange (false) || len != lastBuiltLength || ch != lastBuiltCharacter)
        rebuildImpulseResponse();
}

void VorsogProcessor::rebuildImpulseResponse()
{
    const double sr = currentSampleRate.load();
    const int total = (int) std::round (maxSeconds * sr);
    const float lenSec = lengthParam->load();
    const int character = (int) characterParam->load();
    const int len = juce::jlimit (16, total, (int) std::round (lenSec * sr));
    const int start = total - len;

    lastBuiltLength = lenSec;
    lastBuiltCharacter = character;

    juce::AudioBuffer<float> ir (2, total);
    ir.clear();

    for (int ch = 0; ch < 2; ++ch)
    {
        auto* d = ir.getWritePointer (ch);
        juce::Random rng (1234 + 77 * ch); // feste Seeds -> Ergebnis ist reproduzierbar

        // Rueckwaerts abklingender Rauschhall: -60 dB am Anfang, 0 dB direkt am Wort.
        for (int i = 0; i < len; ++i)
        {
            const float pos = (float) i / (float) juce::jmax (1, len - 1);
            const float env = std::exp (-6.9f * (1.0f - pos));
            d[start + i] = (rng.nextFloat() * 2.0f - 1.0f) * env;
        }

        // Klangfarbe per Filter auf die Impulsantwort
        auto applyFilter = [&] (juce::dsp::IIR::Coefficients<float>::Ptr c)
        {
            juce::dsp::IIR::Filter<float> f (c);
            f.reset();
            for (int i = 0; i < total; ++i)
                d[i] = f.processSample (d[i]);
        };

        const float fs = (float) sr;
        switch (character)
        {
            case 0: applyFilter (juce::dsp::IIR::Coefficients<float>::makeLowPass  (fs, 9000.0f)); break; // Klassisch
            case 1: applyFilter (juce::dsp::IIR::Coefficients<float>::makeLowPass  (fs, 2500.0f)); break; // Dunkel
            case 2: applyFilter (juce::dsp::IIR::Coefficients<float>::makeHighPass (fs, 1500.0f)); break; // Hell
            case 3: applyFilter (juce::dsp::IIR::Coefficients<float>::makeHighPass (fs, 400.0f));         // Telefon
                    applyFilter (juce::dsp::IIR::Coefficients<float>::makeLowPass  (fs, 3400.0f)); break;
            default: break;
        }

        // Auf gleiche Energie normieren, damit die Lautstaerke bei jeder Laenge aehnlich bleibt
        double energy = 0.0;
        for (int i = 0; i < total; ++i)
            energy += (double) d[i] * (double) d[i];

        if (energy > 1.0e-12)
        {
            const float g = (float) (1.0 / std::sqrt (energy));
            for (int i = 0; i < total; ++i)
                d[i] *= g;
        }
    }

    convolution.loadImpulseResponse (std::move (ir), sr,
                                     juce::dsp::Convolution::Stereo::yes,
                                     juce::dsp::Convolution::Trim::no,
                                     juce::dsp::Convolution::Normalise::no);
}

void VorsogProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    if (buffer.getNumChannels() < 2 || numSamples == 0)
        return;

    if (wetBuffer.getNumSamples() < numSamples)
        wetBuffer.setSize (2, numSamples, false, false, true);

    // 1) Wet: Faltung mit der rueckwaerts ansteigenden Impulsantwort
    for (int ch = 0; ch < 2; ++ch)
        wetBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);

    {
        juce::dsp::AudioBlock<float> wetBlock (wetBuffer.getArrayOfWritePointers(), 2, (size_t) numSamples);
        convolution.process (juce::dsp::ProcessContextReplacing<float> (wetBlock));
    }

    // 2) Original um die volle Laenge verzoegern, damit das Wort auf den Peak faellt
    {
        juce::dsp::AudioBlock<float> dryBlock (buffer.getArrayOfWritePointers(), 2, (size_t) numSamples);
        dryDelay.process (juce::dsp::ProcessContextReplacing<float> (dryBlock));
    }

    // 3) Mischen (mit kleinen Rampen gegen Knackser)
    const float amount = amountParam->load();
    const float dryGain = dryParam->load() > 0.5f ? 1.0f : 0.0f;

    for (int ch = 0; ch < 2; ++ch)
    {
        buffer.applyGainRamp (ch, 0, numSamples, prevDryGain, dryGain);
        buffer.addFromWithRamp (ch, 0, wetBuffer.getReadPointer (ch), numSamples, prevAmount, amount);
    }

    prevAmount = amount;
    prevDryGain = dryGain;
}

juce::AudioProcessorEditor* VorsogProcessor::createEditor()
{
    return new juce::GenericAudioProcessorEditor (*this);
}

void VorsogProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void VorsogProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

// Wird vom Plugin-Wrapper aufgerufen, um eine Instanz zu erzeugen.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VorsogProcessor();
}
