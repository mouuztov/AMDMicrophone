//
//  AMDMicrophoneEngine.cpp
//  AMDMicrophone
//
//  Created by Huy Duong on 30/06/2023.
//

#include "AMDMicrophoneEngine.hpp"

#include "AMDMicrophoneCommon.hpp"
#include "AMDMicrophoneDevice.hpp"

#include <IOKit/audio/IOAudioDefines.h>
#include <IOKit/audio/IOAudioDevice.h>
#include <IOKit/audio/IOAudioLevelControl.h>
#include <IOKit/audio/IOAudioToggleControl.h>

#define super IOAudioEngine

OSDefineMetaClassAndStructors(AMDMicrophoneEngine, IOAudioEngine);

bool AMDMicrophoneEngine::createControls()
{
    bool result = false;
    IOAudioControl* control;

    control = IOAudioLevelControl::createVolumeControl(
        volume,
        0,
        MAX_VOLUME,
        (-22 << 16) + (32768),
        0,
        kIOAudioControlChannelIDAll,
        kIOAudioControlChannelNameAll,
        0,
        kIOAudioControlUsageInput
    );
    if (!control)
        goto Done;

    control->setValueChangeHandler((IOAudioControl::IntValueChangeHandler)gainChangeHandler, this);
    addDefaultAudioControl(control);
    control->release();

    control = IOAudioToggleControl::createMuteControl(
        muted,
        kIOAudioControlChannelIDAll,
        kIOAudioControlChannelNameAll,
        1,
        kIOAudioControlUsageInput
    );
    if (!control)
        goto Done;

    control->setValueChangeHandler((IOAudioControl::IntValueChangeHandler)muteChangeHandler, this);
    addDefaultAudioControl(control);
    control->release();

    result = true;

Done:
    return result;
}

IOAudioStream* AMDMicrophoneEngine::createNewAudioStream(
    IOAudioStreamDirection direction, void* sampleBuffer, UInt32 sampleBufferSize
)
{
    IOAudioStream* audioStream;

    audioStream = new IOAudioStream;
    if (audioStream) {
        if (!audioStream->initWithAudioEngine(this, direction, 1))
            audioStream->release();
        else {
            IOAudioSampleRate rate;
            IOAudioStreamFormat format = {
                NUM_CHANNELS,
                kIOAudioStreamSampleFormatLinearPCM,
                kIOAudioStreamNumericRepresentationSignedInt,
                SAMPLE_DEPTH,
                SAMPLE_WIDTH,
                kIOAudioStreamAlignmentLowByte,
                kIOAudioStreamByteOrderLittleEndian,
                true,
                0
            };

            audioStream->setSampleBuffer(sampleBuffer, sampleBufferSize);
            rate.fraction = 0;
            rate.whole = SAMPLE_RATE;
            audioStream->addAvailableFormat(&format, &rate, &rate);
            audioStream->setFormat(&format);
        }
    }

    return audioStream;
}

IOReturn AMDMicrophoneEngine::gainChangeHandler(
    IOService* target, IOAudioControl* gainControl, SInt32 oldValue, SInt32 newValue
)
{
    AMDMicrophoneEngine* that = (AMDMicrophoneEngine*)target;

    if (!that)
        return kIOReturnBadArgument;

    that->volume = newValue;

    return kIOReturnSuccess;
}

IOReturn AMDMicrophoneEngine::muteChangeHandler(
    IOService* target, IOAudioControl* muteControl, SInt32 oldValue, SInt32 newValue
)
{
    AMDMicrophoneEngine* that = (AMDMicrophoneEngine*)target;

    if (!that)
        return kIOReturnBadArgument;

    that->muted = (newValue != 0);

    return kIOReturnSuccess;
}

bool AMDMicrophoneEngine::init(AMDMicrophoneDevice* device)
{
    if (!super::init(NULL))
        return false;

    audioDevice = device;

    return true;
}

void AMDMicrophoneEngine::free()
{
    super::free();
}

bool AMDMicrophoneEngine::initHardware(IOService* provider)
{
    bool result = false;
    IOAudioSampleRate initialSampleRate;
    IOAudioStream* audioStream;

    if (!super::initHardware(provider))
        goto Done;

    setDescription("AMD Digital Microphone");

    initialSampleRate.whole = SAMPLE_RATE;
    initialSampleRate.fraction = 0;
    setSampleRate(&initialSampleRate);
    setNumSampleFramesPerBuffer(NUM_FRAMES);
    setInputSampleOffset(2 * PERIOD_FRAMES);

    if (!createControls())
        goto Done;

    audioStream = createNewAudioStream(
        kIOAudioStreamDirectionInput, audioDevice->dmaDescriptor->getBytesNoCopy(), BUFFER_SIZE
    );
    if (!audioStream)
        goto Done;
    addAudioStream(audioStream);
    audioStream->release();

    result = true;

Done:
    return result;
}

void AMDMicrophoneEngine::stop(IOService* provider)
{
    super::stop(provider);
}

IOReturn AMDMicrophoneEngine::convertInputSamples(
    const void* sampleBuf, void* destBuf, UInt32 firstSampleFrame, UInt32 numSampleFrames,
    const IOAudioStreamFormat* streamFormat, IOAudioStream* audioStream
)
{
    UInt32 numChannels = streamFormat->fNumChannels;
    float* floatDestBuf = (float*)destBuf;
    const SInt32* inputBuf32 = &(((const SInt32*)sampleBuf)[firstSampleFrame * numChannels]);
    float gain = ((float)volume / (float)MAX_VOLUME) * INPUT_SOFTWARE_GAIN;

    if (muted) {
        bzero(destBuf, numSampleFrames * numChannels * sizeof(float));
        return kIOReturnSuccess;
    }

    while (numSampleFrames-- > 0) {
        float fade = 1.0f;
        if (startupFrame < STARTUP_SETTLE_FRAMES) {
            fade = 0.0f;
            startupFrame++;
        } else if (startupFrame < STARTUP_SETTLE_FRAMES + STARTUP_FADE_FRAMES) {
            fade = (float)(startupFrame - STARTUP_SETTLE_FRAMES) / (float)STARTUP_FADE_FRAMES;
            startupFrame++;
        }

        for (UInt32 ch = 0; ch < numChannels; ch++) {
            float raw = (float)(*inputBuf32++) / 2147483648.0f;
            float filtered = raw;

            if (ch < NUM_CHANNELS) {
                filtered = HPF_ALPHA * (hpfPrevOut[ch] + raw - hpfPrevIn[ch]);
                hpfPrevIn[ch] = raw;
                hpfPrevOut[ch] = filtered;
            }

            float out = filtered * gain * fade;
            if (out > 1.0f)
                out = 1.0f;
            else if (out < -1.0f)
                out = -1.0f;

            *floatDestBuf++ = out;
        }
    }

    return kIOReturnSuccess;
}

UInt32 AMDMicrophoneEngine::getCurrentSampleFrame()
{
    return (UInt32)(audioDevice->getRelativeByteCount() % BUFFER_SIZE) / FRAME_SIZE;
}

IOReturn AMDMicrophoneEngine::performAudioEngineStart()
{
    takeTimeStamp(false);
    startupFrame = 0;
    for (UInt32 ch = 0; ch < NUM_CHANNELS; ch++) {
        hpfPrevIn[ch] = 0.0f;
        hpfPrevOut[ch] = 0.0f;
    }

    audioDevice->clearDMABuffer();
    audioDevice->initRingBuffer(ACP_MEM_WINDOW_START, BUFFER_SIZE, PERIOD_SIZE);
    audioDevice->writel(0x0, ACP_WOV_PDM_NO_OF_CHANNELS);
    audioDevice->writel(ACP_PDM_DECIMATION_FACTOR, ACP_WOV_PDM_DECIMATION_FACTOR);

    IOReturn ret = audioDevice->startDMA();
    if (ret != kIOReturnSuccess)
        return ret;

    IODelay(100);
    audioDevice->enableInterrupt();

    return kIOReturnSuccess;
}

IOReturn AMDMicrophoneEngine::performAudioEngineStop()
{
    audioDevice->disableInterrupt();
    audioDevice->stopDMA();

    return kIOReturnSuccess;
}

IOReturn AMDMicrophoneEngine::performFormatChange(
    IOAudioStream* audioStream, const IOAudioStreamFormat* newFormat, const IOAudioSampleRate* newSampleRate
)
{
    IOReturn result = kIOReturnSuccess;

    if (newSampleRate) {
        switch (newSampleRate->whole) {
        case SAMPLE_RATE:
            result = kIOReturnSuccess;
            break;
        default:
            result = kIOReturnUnsupported;
            break;
        }
    }

    return result;
}
