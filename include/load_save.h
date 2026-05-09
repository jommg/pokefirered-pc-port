#ifndef GUARD_LOAD_SAVE_H
#define GUARD_LOAD_SAVE_H

#include "global.h"
#include "pokemon_storage_system.h"

#define SAVEBLOCK_MOVE_RANGE    128

struct LoadedSaveData
{
 /*0x0000*/ struct ItemSlot items[BAG_ITEMS_COUNT];
 /*0x0078*/ struct ItemSlot keyItems[BAG_KEYITEMS_COUNT];
 /*0x00F0*/ struct ItemSlot pokeBalls[BAG_POKEBALLS_COUNT];
 /*0x0130*/ struct ItemSlot TMsHMs[BAG_TMHM_COUNT];
 /*0x0230*/ struct ItemSlot berries[BAG_BERRIES_COUNT];
 /*0x02E8*/ struct Mail mail[MAIL_COUNT];
};

extern bool32 gFlashMemoryPresent;

struct SaveBlocks {
    struct SaveBlock2 saveBlock2;
    u8 saveBlock2_DMA[SAVEBLOCK_MOVE_RANGE];
    struct SaveBlock1 saveBlock1;
    u8 saveBlock1_DMA[SAVEBLOCK_MOVE_RANGE];
    struct PokemonStorage pokemonStorage;
    u8 pokemonStorage_DMA[SAVEBLOCK_MOVE_RANGE];
    struct LoadedSaveData loadedSaveData;
    u32 lastEncryptionKey;
};

extern struct SaveBlocks gSaveBlocks;

#define gSaveBlock2 gSaveBlocks.saveBlock2
#define gSaveBlock2_DMA gSaveBlocks.saveBlock2_DMA
#define gSaveBlock1 gSaveBlocks.saveBlock1
#define gSaveBlock1_DMA gSaveBlocks.saveBlock1_DMA
#define gPokemonStorage gSaveBlocks.pokemonStorage
#define gPokemonStorage_DMA gSaveBlocks.pokemonStorage_DMA
#define gLoadedSaveData gSaveBlocks.loadedSaveData
#define gLastEncryptionKey gSaveBlocks.lastEncryptionKey



void ClearSav2(void);
void ClearSav1(void);
void CheckForFlashMemory(void);
void MoveSaveBlocks_ResetHeap(void);
bool32 GetSecretBase2Field_9(void);
void ClearSecretBase2Field_9(void);
void SetSecretBase2Field_9(void);
void SetSecretBase2Field_9_AndHideBG(void);
void ClearSecretBase2Field_9_2(void);
void SavePlayerParty(void);
void LoadPlayerParty(void);
void SaveSerializedGame(void);
void LoadSerializedGame(void);
void LoadPlayerBag(void);
void SavePlayerBag(void);
void SetSaveBlocksPointers(void);
void MoveSaveBlocks_ResetHeap(void);
void ApplyNewEncryptionKeyToAllEncryptedData(u32 encryptionKey);
void ApplyNewEncryptionKeyToBagItems(u32 encryptionKey);
void ApplyNewEncryptionKeyToWord(u32 * word, u32 encryptionKey);
void ApplyNewEncryptionKeyToHword(u16 * hword, u32 encryptionKey);
void ClearContinueGameWarpStatus2(void);
void SetContinueGameWarpStatusToDynamicWarp(void);
void SetContinueGameWarpStatus(void);
bool32 UseContinueGameWarp(void);
void ClearContinueGameWarpStatus();

#endif // GUARD_LOAD_SAVE_H
