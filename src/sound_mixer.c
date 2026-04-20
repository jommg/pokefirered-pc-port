#include "global.h"
#include "gba/m4a_internal.h"
#include "mp2k_common.h"

#include "cgb_audio.h"


#define VCOUNT_VBLANK 160
#define TOTAL_SCANLINES 228


static inline void GenerateAudio(struct SoundInfo *mixer, struct SoundChannel *chan, struct WaveData *wav, float *outBuffer, u16 samplesPerFrame, float sampleRateReciprocal);
void SampleMixer(struct SoundInfo *mixer, u32 scanlineLimit, u16 samplesPerFrame, float *outBuffer, u8 dmaCounter, u16 maxBufSize);
static inline bool32 TickEnvelope(struct SoundChannel *chan, struct WaveData *wav);
void GeneratePokemonSampleAudio(struct SoundInfo *mixer, struct SoundChannel *chan, s8 *current, float *outBuffer, u16 samplesPerFrame, float sampleRateReciprocal, s32 samplesLeftInWav, signed envR, signed envL, s32 loopLen);
static s8 sub_82DF758(struct SoundChannel *chan, u32 current);

void RunMixerFrame(void) {
    struct SoundInfo *mixer = SOUND_INFO_PTR;
    
    if (mixer->ident != ID_NUMBER) {
        return;
    }
    mixer->ident = ID_NUMBER+1;
    
    u32 maxScanlines = mixer->maxLines;
    if (mixer->maxLines != 0) {
        u32 vcount = REG_VCOUNT;
        maxScanlines += vcount;
        if (vcount < VCOUNT_VBLANK) {
            maxScanlines += TOTAL_SCANLINES;
        }
    }
    
    if (mixer->MPlayMainHead != NULL) {
        mixer->MPlayMainHead(mixer->musicPlayerHead);
    }
    
    mixer->CgbSound();
    
    s32 samplesPerFrame = mixer->pcmSamplesPerVBlank;
    float *outBuffer = mixer->pcmBuffer;
    s32 dmaCounter = mixer->pcmDmaCounter;
    
    if (dmaCounter > 1) {
        outBuffer += samplesPerFrame * (mixer->pcmDmaPeriod - (dmaCounter - 1)) * 2;
    }
    
    SampleMixer(mixer, maxScanlines, samplesPerFrame, outBuffer, dmaCounter, PCM_DMA_BUF_SIZE);
    
    cgb_audio_generate(samplesPerFrame);

}



//__attribute__((target("thumb")))
void SampleMixer(struct SoundInfo *mixer, u32 scanlineLimit, u16 samplesPerFrame, float *outBuffer, u8 dmaCounter, u16 maxBufSize) {
    u32 reverb = mixer->reverb;
    if (reverb) {
        // The vanilla reverb effect outputs a mono sound from four sources:
        //  - L/R channels as they were mixer->framesPerDmaCycle frames ago
        //  - L/R channels as they were (mixer->framesPerDmaCycle - 1) frames ago
        float *tmp1 = outBuffer;
        float *tmp2;
        if (dmaCounter == 2) {
            tmp2 = mixer->pcmBuffer;
        } else {
            tmp2 = outBuffer + samplesPerFrame * 2;
        }
        uf16 i = 0;
        do {
            float s = tmp1[0] + tmp1[1] + tmp2[0] + tmp2[1];
            s *= ((float)reverb / 512.0f);
            tmp1[0] = tmp1[1] = s;
            tmp1+=2;
            tmp2+=2;
        }
        while(++i < samplesPerFrame);
    } else {
        // memset(outBuffer, 0, samplesPerFrame);
        // memset(outBuffer + maxBufSize, 0, samplesPerFrame);
        for (int i = 0; i < samplesPerFrame; i++) {
            float *dst = &outBuffer[i*2];
            dst[1] = dst[0] = 0.0f;
        }
    }
    
    float sampleRateReciprocal = mixer->divFreq;
    sf8 numChans = mixer->maxChans;
    struct SoundChannel *chan = mixer->chans;
    
    for (int i = 0; i < numChans; i++, chan++) {
        struct WaveData *wav = chan->wav;
        
        if (scanlineLimit != 0) {
            uf16 vcount = REG_VCOUNT;
            if (vcount < VCOUNT_VBLANK) {
                vcount += TOTAL_SCANLINES;
            }
            if (vcount >= scanlineLimit) {
                goto returnEarly;
            }
        }
        
        if (TickEnvelope(chan, wav)) 
        {

            GenerateAudio(mixer, chan, wav, outBuffer, samplesPerFrame, sampleRateReciprocal);
        }
    }
returnEarly:
    mixer->ident = ID_NUMBER;
}

// Returns TRUE if channel is still active after moving envelope forward a frame
//__attribute__((target("thumb")))
static inline bool32 TickEnvelope(struct SoundChannel *chan, struct WaveData *wav) {
    // MP2K envelope shape
    //                                                                 |
    // (linear)^                                                       |
    // Attack / \Decay (exponential)                                   |
    //       /   \_                                                    |
    //      /      '.,        Sustain                                  |
    //     /          '.______________                                 |
    //    /                           '-.       Echo (linear)          |
    //   /                 Release (exp) ''--..|\                      |
    //  /                                        \                     |
    
    u8 status = chan->statusFlags;
    if ((status & 0xC7) == 0) {
        return FALSE;
    }
    
    u8 env = 0;
    if ((status & 0x80) == 0) {
        env = chan->envelopeVolume;
        
        if (status & 4) {
            // Note-wise echo
            --chan->pseudoEchoVolume;
            if (chan->pseudoEchoVolume <= 0) {
                chan->statusFlags = 0;
                return FALSE;
            } else {
                return TRUE;
            }
        } else if (status & 0x40) {
            // Release
            chan->envelopeVolume = env * chan->release / 256U;
            u8 echoVol = chan->pseudoEchoVolume;
            if (chan->envelopeVolume > echoVol) {
                return TRUE;
            } else if (echoVol == 0) {
                chan->statusFlags = 0;
                return FALSE;
            } else {
                chan->statusFlags |= 4;
                return TRUE;
            }
        }
        
        switch (status & 3) {
        uf16 newEnv;
        case 2:
            // Decay
            chan->envelopeVolume = env * chan->decay / 256U;
            
            u8 sustain = chan->sustain;
            if (chan->envelopeVolume <= sustain && sustain == 0) {
                // Duplicated echo check from Release section above
                if (chan->pseudoEchoVolume == 0) {
                    chan->statusFlags = 0;
                    return FALSE;
                } else {
                    chan->statusFlags |= 4;
                    return TRUE;
                }
            } else if (chan->envelopeVolume <= sustain) {
                chan->envelopeVolume = sustain;
                --chan->statusFlags;
            }
            break;
        case 3:
        attack:
            newEnv = env + chan->attack;
            if (newEnv > 0xFF) {
                chan->envelopeVolume = 0xFF;
                --chan->statusFlags;
            } else {
                chan->envelopeVolume = newEnv;
            }
            break;
        case 1: // Sustain
        default:
            break;
        }
        
        return TRUE;
    } else if (status & 0x40) {
        // Init and stop cancel each other out
        chan->statusFlags = 0;
        return FALSE;
    } else {
        // Init channel
        chan->statusFlags = 3;
#ifdef POKEMON_EXTENSIONS
        chan->currentPointer = wav->data + chan->count;
        chan->count = wav->size - chan->count;
#else
        chan->currentPointer = wav->data;
        chan->count = wav->size;
#endif
        chan->fw = 0;
        chan->envelopeVolume = 0;
        if (wav->loopFlags & 0xC0) {
            chan->statusFlags |= 0x10;
        }
        goto attack;
    }
}

//__attribute__((target("thumb")))
static inline void GenerateAudio(struct SoundInfo *mixer, struct SoundChannel *chan, struct WaveData *wav, float *outBuffer, u16 samplesPerFrame, float sampleRateReciprocal) {/*, [[[]]]) {*/
    uf8 v = chan->envelopeVolume * (mixer->masterVolume + 1) / 16U;
    chan->envelopeVolumeRight = chan->rightVolume * v / 256U;
    chan->envelopeVolumeLeft = chan->leftVolume * v / 256U;
    
    s32 loopLen = 0;
    s8 *loopStart;
    if (chan->statusFlags & 0x10) {
        loopStart = wav->data + wav->loopStart;
        loopLen = wav->size - wav->loopStart;
    }
    s32 samplesLeftInWav = chan->count;
    s8 *current = chan->currentPointer;
    signed envR = chan->envelopeVolumeRight;
    signed envL = chan->envelopeVolumeLeft;
#ifdef POKEMON_EXTENSIONS
    if (chan->type & 0x30) {
        GeneratePokemonSampleAudio(mixer, chan, current, outBuffer, samplesPerFrame, sampleRateReciprocal, samplesLeftInWav, envR, envL, loopLen);
    }
    else
#endif
    if (chan->type & 8) {
        for (u16 i = 0; i < samplesPerFrame; i++, outBuffer+=2) {
            sf8 c = *(current++);
            
            outBuffer[1] += (c * envR) / 32768.0f;
            outBuffer[0] += (c * envL) / 32768.0f;
            if (--samplesLeftInWav == 0) {
                samplesLeftInWav = loopLen;
                if (loopLen != 0) {
                    current = loopStart;
                } else {
                    chan->statusFlags = 0;
                    return;
                }
            }
        }
        
        chan->count = samplesLeftInWav;
        chan->currentPointer = current;
    } else {
        float finePos = chan->fw;
        float romSamplesPerOutputSample = chan->frequency * sampleRateReciprocal;

        sf16 b = current[0];
        sf16 m = current[1] - b;
        current += 1;
        
        for (u16 i = 0; i < samplesPerFrame; i++, outBuffer+=2) {
            // Use linear interpolation to calculate a value between the current sample in the wav
            // and the next sample. Also cancel out the 9.23 stuff
            float sample = (finePos * m) + b;
            
            outBuffer[1] += (sample * envR) / 32768.0f;
            outBuffer[0] += (sample * envL) / 32768.0f;
            
            finePos += romSamplesPerOutputSample;
            u32 newCoarsePos = finePos;
            if (newCoarsePos != 0) {
                finePos -= (int)finePos;
                samplesLeftInWav -= newCoarsePos;
                if (samplesLeftInWav <= 0) {
                    if (loopLen != 0) {
                        current = loopStart;
                        newCoarsePos = -samplesLeftInWav;
                        samplesLeftInWav += loopLen;
                        while (samplesLeftInWav <= 0) {
                            newCoarsePos -= loopLen;
                            samplesLeftInWav += loopLen;
                        }
                        b = current[newCoarsePos];
                        m = current[newCoarsePos + 1] - b;
                        current += newCoarsePos + 1;
                    } else {
                        chan->statusFlags = 0;
                        return;
                    }
                } else {
                    b = current[newCoarsePos - 1];
                    m = current[newCoarsePos] - b;
                    current += newCoarsePos;
                }
            }
        }
        
        chan->fw = finePos;
        chan->count = samplesLeftInWav;
        chan->currentPointer = current - 1;
    }
}


void GeneratePokemonSampleAudio(struct SoundInfo *mixer, struct SoundChannel *chan, s8 *current, float *outBuffer, u16 samplesPerFrame, float sampleRateReciprocal, s32 samplesLeftInWav, signed envR, signed envL, s32 loopLen) {
    struct WaveData *wav = chan->wav; // r6
    float finePos = chan->fw;
    if((chan->statusFlags & 0x20) == 0) {
        chan->statusFlags |= 0x20;
        if(chan->type & 0x10) {
            s8 *waveEnd = wav->data + wav->size;
            current = wav->data + (waveEnd - current);
            chan->currentPointer = current;
        }
        if(wav->type != 0) {
            current -= (uintptr_t)&wav->data;
            chan->currentPointer = current;
        }
    }
    float romSamplesPerOutputSample = chan->type & 8 ? 1.0f : chan->frequency * sampleRateReciprocal;
    if(wav->type != 0) { // is compressed
        chan->blockCount = 0xFF000000;
        if(chan->type & 0x10) { // is reverse
            current -= 1;
            sf16 b = sub_82DF758(chan, (uintptr_t)current);
            sf16 m = sub_82DF758(chan, (uintptr_t)current - 1) - b;

            for (u16 i = 0; i < samplesPerFrame; i++, outBuffer+=2) {
                float sample = (finePos * m) + b;
                
                outBuffer[1] += (sample * envR) / 32768.0f;
                outBuffer[0] += (sample * envL) / 32768.0f;
                
                finePos += romSamplesPerOutputSample;
                int newCoarsePos = finePos;
                if (newCoarsePos != 0) {
                    finePos -= (int)finePos;
                    samplesLeftInWav -= newCoarsePos;
                    if (samplesLeftInWav <= 0) {
                        chan->statusFlags = 0;
                        break;
                    }
                    else {
                        current -= newCoarsePos;
                        b = sub_82DF758(chan, (uintptr_t)current);
                        m = sub_82DF758(chan, (uintptr_t)current - 1) - b;
                    }
                }
            }
            
            chan->fw = finePos;
            chan->count = samplesLeftInWav;
            chan->currentPointer = current + 1;
        }
        else {
            sf16 b = sub_82DF758(chan, (uintptr_t)current);
            sf16 m = sub_82DF758(chan, (uintptr_t)current + 1) - b;
            current += 1;
        
            for (u16 i = 0; i < samplesPerFrame; i++, outBuffer+=2) {
                float sample = (finePos * m) + b;
                
                outBuffer[1] += (sample * envR) / 32768.0f;
                outBuffer[0] += (sample * envL) / 32768.0f;
                
                finePos += romSamplesPerOutputSample;
                u32 newCoarsePos = finePos; // lr
                if (newCoarsePos != 0) {
                    finePos -= (int)finePos;
                    samplesLeftInWav -= newCoarsePos;
                    if (samplesLeftInWav <= 0) {
                        if (loopLen != 0) {
                            current = chan->wav->loopStart;
                            newCoarsePos = -samplesLeftInWav;
                            samplesLeftInWav += loopLen;
                            while (samplesLeftInWav <= 0) {
                                newCoarsePos -= loopLen;
                                samplesLeftInWav += loopLen;
                            }
                            current += newCoarsePos;
                            b = sub_82DF758(chan, (uintptr_t)current);
                            m = sub_82DF758(chan, (uintptr_t)current + 1) - b;
                            current += 1;
                        } else {
                            chan->statusFlags = 0;
                            return;
                        }
                    } else {
                        current += newCoarsePos - 1;
                        b = sub_82DF758(chan, (uintptr_t)current);
                        m = sub_82DF758(chan, (uintptr_t)current + 1) - b;    
                        current += 1;
                    }
                }
            }
            
            chan->fw = finePos;
            chan->count = samplesLeftInWav;
            chan->currentPointer = current - 1;
        }
    }
    else {
        if(chan->type & 0x10) { // is reverse
            current -= 1;
            sf16 b = current[0];
            sf16 m = current[-1] - b;
            
            for (u16 i = 0; i < samplesPerFrame; i++, outBuffer+=2) {
                float sample = (finePos * m) + b;
                
                outBuffer[1] += (sample * envR) / 32768.0f;
                outBuffer[0] += (sample * envL) / 32768.0f;
                
                finePos += romSamplesPerOutputSample;
                int newCoarsePos = finePos;
                if (newCoarsePos != 0) {
                    finePos -= (int)finePos;
                    samplesLeftInWav -= newCoarsePos;
                    if (samplesLeftInWav <= 0) {
                        chan->statusFlags = 0;
                        break;
                    }
                    else {
                        current -= newCoarsePos;
                        b = current[0];
                        m = current[-1] - b;
                    }
                }
            }
            
            chan->fw = finePos;
            chan->count = samplesLeftInWav;
            chan->currentPointer = current + 1;
        }
    }
}

s8 gBDPCMBlockBuffer[64];
extern const s8 gDeltaEncodingTable[];

static s8 sub_82DF758(struct SoundChannel *chan, u32 current) {
    u32 blockOffset = current >> 6; // current / 64
    u8 * blockPtr;
    int i;
    //In route 102 lotad wild battle when it growls crashes the game because it decompresses out of bounds data
    //I gave it its own printf error so it wouldn't get forgotten as this needs a more proper fix
    if (chan->wav->size < blockOffset * 0x21) {
            printf("Out of bounds decompress in %s wav->size = %u blockPtr = %u\n", __func__, chan->wav->size, blockOffset * 0x21);
            return gBDPCMBlockBuffer[current & 63];
    }
    
    if(chan->blockCount != blockOffset) { // decode block if not decoded
        s32 s;
        chan->blockCount = blockOffset;
        blockPtr = chan->wav->data + chan->blockCount * 0x21;
        gBDPCMBlockBuffer[0] = s = (s8)*blockPtr++;
        gBDPCMBlockBuffer[1] = s += gDeltaEncodingTable[*blockPtr++ & 0xF];
        for(i = 2; i < 64; i+=2) {
            u32 temp = *blockPtr++;
            gBDPCMBlockBuffer[i] = s += gDeltaEncodingTable[temp >> 4];
            gBDPCMBlockBuffer[i+1] = s += gDeltaEncodingTable[temp & 0xF];
        }
    }
    return gBDPCMBlockBuffer[current & 63]; // index same as current % 64
}
