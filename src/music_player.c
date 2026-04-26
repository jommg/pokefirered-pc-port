#include "mp2k_common.h"
#include "gba/types.h"
#include "gba/m4a_internal.h"
#include "platform.h"

// Don't uncomment this. vvvvv
// #define POKEMON_EXTENSIONS

static u32 MidiKeyToFreq(struct WaveData *wav, u8 key, u8 pitch);
extern void * const gMPlayJumpTableTemplate[];
extern const u8 gScaleTable[];
extern const u32 gFreqTable[];
extern const u8 gClockTable[];
float audioBuffer [PCM_DMA_BUF_SIZE];

u32 umul3232H32(u32 a, u32 b) {
    u64 result = a;
    result *= b;
    return result >> 32;
}

void SoundMainBTM(void *ptr)
{
    CpuFill32(0, ptr, 0x40);
}

// Removes chan from the doubly-linked list of channels associated with chan->track.
// Gonna rename this to like "FreeChannel" or something, similar to VGMS
void MP2KClearChain(struct SoundChannel *chan) {
    struct MusicPlayerTrack *track = chan->track;
    if (chan->track == NULL) {
        return;
    }
    struct SoundChannel *next = chan->nextChannelPointer;
    struct SoundChannel *prev = chan->prevChannelPointer;
    
    if (prev != NULL) {
        prev->nextChannelPointer = next;
    } else {
        track->chan = next;
    }
    
    if (next != NULL) {
        next->prevChannelPointer = prev;
    }
    
    chan->track = NULL;
}

// In case newer compilers are too dumb to remove this logic at compile time.
#define SKIP_GBA_BIOS_CHECKS
// #define NOT_GBA

#if defined(SKIP_GBA_BIOS_CHECKS) || defined(NOT_GBA)
#define VERIFY_PTR(x) do; while (0)
#else
#define VERIFY_PTR(x) do {\
    uintptr_t y = (uintptr_t)(x);\
    if (y < EWRAM_START && (y < (uintptr_t)&gMPlayJumpTableTemplate || y >= 0x40000)) {\
        ret = 0;\
    }\
} while (0)
#endif

static u8 SafeDereferenceU8(u8 *addr) {
    u8 ret = *addr;
    VERIFY_PTR(addr);
    return ret;
}

static u32 SafeDereferenceU32(u32 *addr) {
    u32 ret = *addr;
    VERIFY_PTR(addr);
    return ret;
}

static u8 *SafeDereferenceU8Ptr(u8 **addr) {
    u8 *ret = *addr;
    VERIFY_PTR(addr);
    return ret;
}

static u32 *SafeDereferenceU32Ptr(u32 **addr) {
    u32 *ret = *addr;
    VERIFY_PTR(addr);
    return ret;
}

static struct WaveData *SafeDereferenceWavDataPtr(struct WaveData **addr) {
    struct WaveData *ret = *addr;
    VERIFY_PTR(addr);
    return ret;
}

static struct ToneData *SafeDereferenceMP2KInstrumentPtr(struct ToneData **addr) {
    struct ToneData *ret = *addr;
    VERIFY_PTR(addr);
    return ret;
}

static void *SafeDereferenceVoidPtr(void **addr) {
    void *ret = *addr;
    VERIFY_PTR(addr);
    return ret;
}

#ifndef NOT_GBA
// I read an article about undefined behavior today so I'm feeling especially cautious
// I'm definitely bringing this onto compiler explorer for some laughs... heh...
// ...Sorry
struct ToneData SafeDereferenceMP2KInstrument(struct ToneData *addr) {
    struct ToneData instrument;
    if (addr->type == SafeDereferenceU8(&addr->type)
     && addr->drumKey == SafeDereferenceU8(&addr->drumKey)
     && addr->cgbLength == SafeDereferenceU8(&addr->cgbLength)
     && addr->panSweep == SafeDereferenceU8(&addr->panSweep)) {
         instrument.type = addr->type;
         instrument.drumKey = addr->drumKey;
         instrument.cgbLength = addr->cgbLength;
         instrument.panSweep = addr->panSweep;
    } else {
        instrument.type = 0;
        instrument.drumKey = 0;
        instrument.cgbLength = 0;
        instrument.panSweep = 0;
    }
    
    // I don't know how much the optimizer can eff with weird union stuff so I might as well go through
    // all the steps to check which union member to access...?
    if (instrument.type & 0xC0) {
        if (addr->group == SafeDereferenceMP2KInstrumentPtr(&addr->group)) {
            instrument.group = addr->group;
        } else {
            instrument.group = NULL;
        }
        
        if (addr->keySplitTable == SafeDereferenceU8Ptr(&addr->keySplitTable)) {
            instrument.keySplitTable = addr->keySplitTable;
        } else {
            instrument.keySplitTable = NULL;
        }
        return instrument;
    } else if (instrument.type & 0x7) {
        if ((instrument.type & 0x7) == 3) {
            if (addr->cgb3Sample == SafeDereferenceU32Ptr(&addr->cgb3Sample)) {
                instrument.cgb3Sample = addr->cgb3Sample;
            } else {
                instrument.cgb3Sample = NULL;
            }
        } else {
            if (addr->squareNoiseConfig == SafeDereferenceU32(&addr->squareNoiseConfig)) {
                instrument.squareNoiseConfig = addr->squareNoiseConfig;
            } else {
                instrument.squareNoiseConfig = 0;
            }
        }
    } else {
        if (addr->wav == SafeDereferenceWavDataPtr(&addr->wav)) {
            instrument.wav = addr->wav;
        } else {
            instrument.wav = NULL;
        }
    }
    
    if (addr->attack == SafeDereferenceU8(&addr->attack)
     && addr->decay == SafeDereferenceU8(&addr->decay)
     && addr->sustain == SafeDereferenceU8(&addr->sustain)
     && addr->release == SafeDereferenceU8(&addr->release)) {
        instrument.attack = addr->attack;
        instrument.decay = addr->decay;
        instrument.sustain = addr->sustain;
        instrument.release = addr->release;
    } else {
        instrument.attack = 0;
        instrument.decay = 0;
        instrument.sustain = 0;
        instrument.release = 0;
    }
    return instrument;
}
#endif

#undef VERIFY_PTR

u8 ConsumeTrackByte(struct MusicPlayerTrack *track) {
    u8 *ptr = track->cmdPtr++;
    return SafeDereferenceU8(ptr);
}

void MPlayJumpTableCopy(void **mplayJumpTable) {
    for (uf8 i = 0; i < 36; i++) {
        mplayJumpTable[i] = SafeDereferenceVoidPtr(&gMPlayJumpTableTemplate[i]);
    }
}

// Ends the current track. (Fine as in the Italian musical word, not English)
void MP2K_event_fine(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    struct MusicPlayerTrack *r5 = track;
    for (struct SoundChannel *chan = track->chan; chan != NULL; chan = chan->nextChannelPointer) {
        if (chan->statusFlags & 0xC7) {
            chan->statusFlags |= 0x40;
        }
        MP2KClearChain(chan);
    }
    track->flags = 0;
}

// Sets the track's cmdPtr to the specified address.
void MP2K_event_goto(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
#ifdef NOT_GBA
    u8 *addr;
    memcpy(&addr, track->cmdPtr, sizeof(u8 *));
    track->cmdPtr = addr;
#else
    u8 *cmdPtr = track->cmdPtr;
    uintptr_t addr = 0;
    for (size_t i = sizeof(uintptr_t) - 1; i > 0; i--) {
        addr |= cmdPtr[i];
        addr <<= 8;
    }
    addr |= SafeDereferenceU8(cmdPtr);
    track->cmdPtr = (u8*)addr;
#endif
}

// Sets the track's cmdPtr to the specified address after backing up its current position.
void MP2K_event_patt(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    u8 level = track->patternLevel;
    if (level < 3) {
        track->patternStack[level] = track->cmdPtr + sizeof(u8 *);
        track->patternLevel++;
        MP2K_event_goto(unused, track);
    } else {
        // Stop playing this track, as an indication to the music programmer that they need to quit
        // nesting patterns so darn much.
        MP2K_event_fine(unused, track);
    }
}

// Marks the end of the current pattern, if there is one, by resetting the pattern to the
// most recently saved value.
void MP2K_event_pend(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    if (track->patternLevel != 0) {
        u8 index = --track->patternLevel;
        track->cmdPtr = track->patternStack[index];
    }
}

// Loops back until a REPT event has been reached the specified number of times
void MP2K_event_rept(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    if (*track->cmdPtr == 0) {
        // "Repeat 0 times" == loop forever
        track->cmdPtr++;
        MP2K_event_goto(unused, track);
    } else {
        u8 repeatCount = ++track->repN;
        if (repeatCount < ConsumeTrackByte(track)) {
            MP2K_event_goto(unused, track);
        } else {
            track->repN = 0;
            track->cmdPtr += sizeof(u8) + sizeof(u8 *);
        }
    }
}

// Sets the note priority for new notes in this track.
void MP2K_event_prio(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->priority = ConsumeTrackByte(track);
}

// Sets the BPM of all tracks to the specified tempo (in beats per half-minute, because 255 as a max tempo
// kinda sucks but 510 is plenty).
void MP2K_event_tempo(struct MusicPlayerInfo *player, struct MusicPlayerTrack *track) {
    u16 bpm = ConsumeTrackByte(track);
    bpm *= 2;
    player->tempoD = bpm;
    player->tempoI = (bpm * player->tempoU) / 256;
}

void MP2K_event_keysh(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->keyShift = ConsumeTrackByte(track);
    track->flags |= 0xC;
}

void MP2K_event_voice(struct MusicPlayerInfo *player, struct MusicPlayerTrack *track) {
    u8 voice = *(track->cmdPtr++);
    struct ToneData *instrument = &player->tone[voice];
#ifdef NOT_GBA
    track->tone = *instrument;
#else
    track->instrument = SafeDereferenceMP2KInstrument(instrument);
#endif
}

void MP2K_event_vol(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->vol = ConsumeTrackByte(track);
    track->flags |= 0x3;
}

void MP2K_event_pan(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->pan = ConsumeTrackByte(track) - 0x40;
    track->flags |= 0x3;
}

void MP2K_event_bend(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->bend = ConsumeTrackByte(track) - 0x40;
    track->flags |= 0xC;
}

void MP2K_event_bendr(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->bendRange = ConsumeTrackByte(track);
    track->flags |= 0xC;
}

void MP2K_event_lfodl(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->lfoDelay = ConsumeTrackByte(track);
}

void MP2K_event_modt(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    u8 type = ConsumeTrackByte(track);
    if (type != track->modT) {
        track->modT = type;
        track->flags |= 0xF;
    }
}

void MP2K_event_tune(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->tune = ConsumeTrackByte(track) - 0x40;
    track->flags |= 0xC;
}

void MP2K_event_port(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    // I'm really curious whether any games actually use this event...
#ifdef NOT_GBA
    // I assume anything done by this command will get immediately overwritten by CgbSound?
    track->cmdPtr += 2;
#else
    vu8* offset = (vu8 *)(REG_ADDR_NR10 + *(track->cmdPtr++));
    *offset = ConsumeTrackByte(track);
#endif
}

void MP2KPlayerMain(void *voidPtrPlayer) {
    struct MusicPlayerInfo *player = (struct MusicPlayerInfo *)voidPtrPlayer;
    struct SoundInfo *mixer = SOUND_INFO_PTR;

    if (player->ident != ID_NUMBER) {
        return;
    }
    player->ident = ID_NUMBER+1;
    
    if (player->MPlayMainNext != NULL) {
        player->MPlayMainNext(player->musicPlayerNext);
    }
    
    if (player->status & MUSICPLAYER_STATUS_PAUSE) {
        goto returnEarly;
    }
    FadeOutBody(voidPtrPlayer);
    if (player->status & MUSICPLAYER_STATUS_PAUSE) {
        goto returnEarly;
    }
    
    player->tempoC += player->tempoI;
    while (player->tempoC >= 150) {
        u16 trackBits = 0;
        
        for (u32 i = 0; i < player->trackCount; i++) {
            struct MusicPlayerTrack *currentTrack = player->tracks + i;
            struct SoundChannel *chan;
            if ((currentTrack->flags & MPT_FLG_EXIST) == 0) {
                continue;
            }
            trackBits |= (1 << i);
            
            chan = currentTrack->chan;
            while (chan != NULL) {
                if ((chan->statusFlags & SOUND_CHANNEL_SF_ON) == 0) {
                    MP2KClearChain(chan);
                } else if (chan->gateTime != 0 && --chan->gateTime == 0) {
                    chan->statusFlags |= SOUND_CHANNEL_SF_STOP;
                }
                chan = chan->nextChannelPointer;
            }
            
            if (currentTrack->flags & MPT_FLG_START) {
                CpuFill32(0, currentTrack, 0x40);
                currentTrack->flags = MPT_FLG_EXIST;
                currentTrack->bendRange = 2;
                currentTrack->volX = 64;
                currentTrack->lfoSpeed = 22;
                currentTrack->tone.type = 1;
            }
            
            while (currentTrack->wait == 0) {
                u8 event = *currentTrack->cmdPtr;
                if (event < 0x80) {
                    event = currentTrack->runningStatus;
                } else {
                    currentTrack->cmdPtr++;
                    if (event >= 0xBD) {
                        currentTrack->runningStatus = event;
                    }
                }
                
                if (event >= 0xCF) {
                    mixer->plynote(event - 0xCF, player, currentTrack);
                } else if (event >= 0xB1) {
                    void (*eventFunc)(struct MusicPlayerInfo *, struct MusicPlayerTrack *);
                    player->cmd = event - 0xB1;
                    eventFunc = mixer->MPlayJumpTable[player->cmd];
                    eventFunc(player, currentTrack);
                    
                    if (currentTrack->flags == 0) {
                        goto nextTrack;
                    }
                } else {
                    currentTrack->wait = gClockTable[event - 0x80];
                }
            }
            
            currentTrack->wait--;
            
            if (currentTrack->lfoSpeed != 0 && currentTrack->mod != 0) {
                if (currentTrack->lfoDelayC != 0U) {
                    currentTrack->lfoDelayC--;
                    goto nextTrack;
                }
                
                currentTrack->lfoSpeedC += currentTrack->lfoSpeed;
                
                s8 r;
                if (currentTrack->lfoSpeedC >= 0x40U && currentTrack->lfoSpeedC < 0xC0U) {
                    r = 128 - currentTrack->lfoSpeedC;
                } else if (currentTrack->lfoSpeedC >= 0xC0U) {
                    // Unsigned -> signed casts where the value is out of range are implementation defined.
                    // Why not add a few extra lines to make behavior the same for literally everyone?
                    r = currentTrack->lfoSpeedC - 256;
                } else {
                    r = currentTrack->lfoSpeedC;
                }
                r = FLOOR_DIV_POW2(currentTrack->mod * r, 64);
                
                if (r != currentTrack->modM) {
                    currentTrack->modM = r;
                    if (currentTrack->modT == 0) {
                        currentTrack->flags |= MPT_FLG_PITCHG;
                    } else {
                        currentTrack->flags |= MPT_FLG_VOLCHG;
                    }
                }
            }
            
            nextTrack:;
        }         
        player->clock++;
        if (trackBits == 0) {
            player->status = MUSICPLAYER_STATUS_PAUSE;
            goto returnEarly;
        }
        player->status = trackBits;
        player->tempoC -= 150;
    }
    
    u32 i = 0;

    do {
        struct MusicPlayerTrack *track = player->tracks + i;

        if ((track->flags & MPT_FLG_EXIST) == 0 || (track->flags & 0xF) == 0) {
            continue;
        }
        TrkVolPitSet(player, track);
        for (struct SoundChannel *chan = track->chan; chan != NULL; chan = chan->nextChannelPointer) {
            if ((chan->statusFlags & 0xC7) == 0) {
                MP2KClearChain(chan);
                continue;
            }
            u8 cgbType = chan->type & 0x7;
            if (track->flags & MPT_FLG_VOLCHG) {
                ChnVolSetAsm(chan, track);
                if (cgbType != 0) {
                    chan->cgbStatus |= 1;
                }
            }
            if (track->flags & MPT_FLG_PITCHG) {
                s32 key = chan->key + track->keyM;
                if (key < 0) {
                    key = 0;
                }
                if (cgbType != 0) {
                    chan->frequency = mixer->MidiKeyToCgbFreq(cgbType, key, track->pitM);
                    chan->cgbStatus |= 0x2;
                } else {
                    chan->frequency = MidiKeyToFreq(chan->wav, key, track->pitM);
                }
            }
        }
        track->flags &= ~0xF;
    }
    while(++i < player->trackCount);
returnEarly: ;
    player->ident = ID_NUMBER;
}

void TrackStop(struct MusicPlayerInfo *player, struct MusicPlayerTrack *track) {
    printf("TrackStop:508\n");
    if (track->flags & 0x80) {
        printf("TrackStop:510\n");
        for (struct SoundChannel *chan = track->chan; chan != NULL; chan = chan->nextChannelPointer) {
            printf("TrackStop:512\n");
            if (chan->statusFlags != 0) {
                printf("TrackStop:514\n");
                u8 cgbType = chan->type & 0x7;
                printf("TrackStop:516\n");
                if (cgbType != 0) {
                    printf("TrackStop:518\n");
                    struct SoundInfo *mixer = SOUND_INFO_PTR;
                    printf("TrackStop:520\n");
                    mixer->CgbOscOff(cgbType);
                    printf("TrackStop:522\n");
                }
                printf("TrackStop:524\n");
                chan->statusFlags = 0;
                printf("TrackStop:526\n");
            }
            printf("TrackStop:528\n");
            chan->track = NULL;
            printf("TrackStop:530\n");
        }
        printf("TrackStop:532\n");
        track->chan = NULL;
        printf("TrackStop:534\n");
    }
    printf("TrackStop:536\n");
}

void ChnVolSetAsm(struct SoundChannel *chan, struct MusicPlayerTrack *track) {
    s8 forcedPan = chan->rhythmPan;
    u32 rightVolume = (u8)(forcedPan + 128) * chan->velocity * track->volMR / 128 / 128;
    if (rightVolume > 0xFF) {
        rightVolume = 0xFF;
    }
    chan->rightVolume = rightVolume;
    
    u32 leftVolume = (u8)(127 - forcedPan) * chan->velocity * track->volML / 128 / 128;
    if (leftVolume > 0xFF) {
        leftVolume = 0xFF;
    }
    chan->leftVolume = leftVolume;
}

void MP2K_event_nxx(u8 clock, struct MusicPlayerInfo *player, struct MusicPlayerTrack *track) { // ply_note
    struct SoundInfo *mixer = SOUND_INFO_PTR;
    
    // A note can be anywhere from 1 to 4 bytes long. First is always the note length...
    track->gateTime = gClockTable[clock];
    if (*track->cmdPtr < 0x80) {
        // Then the note name...
        track->key = *(track->cmdPtr++);
        if (*track->cmdPtr < 0x80) {
            // Then the velocity...
            track->velocity = *(track->cmdPtr++);
            if (*track->cmdPtr < 0x80) {
                // Then a number to add ticks to get exotic or more precise note lengths without TIE.
                track->gateTime += *(track->cmdPtr++);
            }
        }
    }
    
    // sp14
    s8 forcedPan = 0;
    // First r4, then r9
    struct ToneData *instrument = &track->tone;
    // sp8
    u8 key = track->key;
    u8 type = instrument->type;
    
    if (type & (TONEDATA_TYPE_RHY | TONEDATA_TYPE_SPL)) {
        u8 instrumentIndex;
        if (instrument->type & TONEDATA_TYPE_SPL) {
            instrumentIndex = instrument->keySplitTable[track->key];
        } else {
            instrumentIndex = track->key;
        }
        
        instrument = instrument->group + instrumentIndex;
        if (instrument->type & (TONEDATA_TYPE_RHY | TONEDATA_TYPE_SPL)) {
            return;
        }
        if (type & TONEDATA_TYPE_RHY) {
            if (instrument->pan_sweep & 0x80) {
                forcedPan = ((s8)(instrument->pan_sweep & 0x7F) - 0x40) * 2;
            }
            key = instrument->key;
        }
    }
    
    // sp10
    uf16 priority = player->priority + track->priority;
    if (priority > 0xFF) {
        priority = 0xFF;
    }
    
    u8 cgbType = instrument->type & TONEDATA_TYPE_CGB;
    struct SoundChannel *chan;
    
    if (cgbType != 0) {
        if (mixer->cgbChans == NULL) {
            return;
        }
        // There's only one CgbChannel of a given type, so we don't need to loop to find it.
        chan = mixer->cgbChans + cgbType - 1;
        
        // If this channel is running and not stopped,
        if ((chan->statusFlags & SOUND_CHANNEL_SF_ON) 
        && (chan->statusFlags & SOUND_CHANNEL_SF_STOP) == 0) {
            // then make sure this note is higher priority (or same priority but from a later track).
            if (chan->priority > priority || (chan->priority == priority && chan->track < track)) {
                return;
            }
        }
    } else {
        uf16 p = priority;
        struct MusicPlayerTrack *t = track;
        bool32 foundStoppingChannel = FALSE;
        chan = NULL;
        u8 maxChans = mixer->maxChans;
        struct SoundChannel *currChan = mixer->chans;
        
        for (uf8 i = 0; i < maxChans; i++, currChan++) {
            if ((currChan->statusFlags & SOUND_CHANNEL_SF_ON) == 0) {
                // Hey, we found a completely inactive channel! Let's use that.
                chan = currChan;
                break;
            }
            
            if (currChan->statusFlags & SOUND_CHANNEL_SF_STOP && !foundStoppingChannel) {
                // In the absence of a completely finalized channel, we can take over one that's about to
                // finalize. That's a tier above any channel that's currently playing a note.
                foundStoppingChannel = TRUE;
                p = currChan->priority;
                t = currChan->track;
                chan = currChan;
            } else if ((currChan->statusFlags & SOUND_CHANNEL_SF_STOP && foundStoppingChannel)
                   || ((currChan->statusFlags & SOUND_CHANNEL_SF_STOP) == 0 && !foundStoppingChannel)) {
                // The channel we're checking is on the same tier, so check the priority and track order
                if (currChan->priority < p) {
                    p = currChan->priority;
                    t = currChan->track;
                    chan = currChan;
                } else if (currChan->priority == p && currChan->track > t) {
                    t = currChan->track;
                    chan = currChan;
                } else if (currChan->priority == p && currChan->track == t) {
                    chan = currChan;
                }
            }
        }
        
    }
    
    if (chan == NULL) {
        return;
    }
    MP2KClearChain(chan);
    
    chan->prevChannelPointer = NULL;
    chan->nextChannelPointer = track->chan;
    if (track->chan != NULL) {
        track->chan->prevChannelPointer = chan;
    }
    track->chan = chan;
    chan->track = track;
    
    track->lfoDelayC = track->lfoDelay;
    if (track->lfoDelay != 0) {
        ClearModM(track);
    }
    TrkVolPitSet(player, track);
    
    chan->gateTime = track->gateTime;
    chan->midiKey = track->key;
    chan->velocity = track->velocity;
    chan->priority = priority;
    chan->key = key;
    chan->rhythmPan = forcedPan;
    chan->type = instrument->type;
    chan->wav = instrument->wav;
    chan->attack = instrument->attack;
    chan->decay = instrument->decay;
    chan->sustain = instrument->sustain;
    chan->release = instrument->release;
    chan->pseudoEchoVolume = track->pseudoEchoVolume;
    chan->pseudoEchoLength = track->pseudoEchoLength;
    ChnVolSetAsm(chan, track);
    
    // Avoid promoting keyShiftCalculated to u8 by splitting the addition into a separate statement
    sf16 transposedKey = chan->key;
    transposedKey += track->keyM;
    if (transposedKey < 0) {
        transposedKey = 0;
    }
    
    if (cgbType != 0) {
        //struct CgbChannel *cgbChan = (struct CgbChannel *)chan;
        chan->length = instrument->length;
        if (instrument->pan_sweep & 0x80 || (instrument->pan_sweep & 0x70) == 0) {
            chan->sweep = 8;
        } else {
            chan->sweep = instrument->pan_sweep;
        }
        
        chan->frequency = mixer->MidiKeyToCgbFreq(cgbType, transposedKey, track->pitM);
    } else {
#ifdef POKEMON_EXTENSIONS
        chan->count = track->unk_3C;
#endif
        chan->frequency = MidiKeyToFreq(chan->wav, transposedKey, track->pitM);
    }
    
    chan->statusFlags = SOUND_CHANNEL_SF_START;
    track->flags &= ~0xF;
}

void MP2K_event_endtie(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    u8 key = *track->cmdPtr;
    if (key < 0x80) {
        track->key = key;
        track->cmdPtr++;
    } else {
        key = track->key;
    }
    
    struct SoundChannel *chan = track->chan;
    while (chan != NULL) {
        if (chan->statusFlags & 0x83 && (chan->statusFlags & 0x40) == 0 && chan->midiKey == key) {
            chan->statusFlags |= 0x40;
            return;
        }
        chan = chan->nextChannelPointer;
    }
}

void MP2K_event_lfos(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->lfoSpeed = *(track->cmdPtr++);
    if (track->lfoSpeed == 0) {
        ClearModM(track);
    }
}

void MP2K_event_mod(struct MusicPlayerInfo *unused, struct MusicPlayerTrack *track) {
    track->mod = *(track->cmdPtr++);
    if (track->mod == 0) {
        ClearModM(track);
    }
}

void m4aSoundVSync(void)
{
    struct SoundInfo *mixer = SOUND_INFO_PTR;
    if(mixer->ident-ID_NUMBER <= 1)
    {
        s32 samplesPerFrame = mixer->pcmSamplesPerVBlank * 2;
        float *m4aBuffer = mixer->pcmBuffer;
        float *cgbBuffer = cgb_get_buffer();
        s32 dmaCounter = mixer->pcmDmaCounter;

        if (dmaCounter > 1) {
            m4aBuffer += samplesPerFrame * (mixer->pcmDmaPeriod - (dmaCounter - 1));
        }

        for(u32 i = 0; i < samplesPerFrame; i++)
            audioBuffer[i] = m4aBuffer[i] + cgbBuffer[i];

        Platform_QueueAudio(audioBuffer, samplesPerFrame * 4);
        if((s8)(--mixer->pcmDmaCounter) <= 0)
            mixer->pcmDmaCounter = mixer->pcmDmaPeriod;
    }

}

#if 0
// In:
// - wav: pointer to sample
// - key: the note after being transposed. If pitch bend puts it between notes, then the note below.
// - pitch: how many 256ths of a semitone above `key` the current note is.
// Out:
// - The frequency in Hz at which the sample should be played back.

u32 MidiKeyToFreq(struct WaveData *wav, u8 key, u8 pitch) {
    if (key > 178) {
        key = 178;
        pitch = 255;
    }
    
    // Alternatively, note = key % 12 and octave = 14 - (key / 12)
    u8 note = gScaleTable[key] & 0xF;
    u8 octave = gScaleTable[key] >> 4;
    u8 nextNote = gScaleTable[key + 1] & 0xF;
    u8 nextOctave = gScaleTable[key + 1] >> 4;
    
    u32 baseFreq1 = gFreqTable[note] >> octave;
    u32 baseFreq2 = gFreqTable[nextNote] >> nextOctave;
    
    u32 freqDifference = umul3232H32(baseFreq2 - baseFreq1, pitch << 24);
    // This is added by me. The real GBA and GBA BIOS don't verify this address, and as a result the
    // BIOS's memory can be dumped.
    u32 freq = SafeDereferenceU32(&wav->freq);
    return umul3232H32(freq, baseFreq1 + freqDifference);
}
#endif
