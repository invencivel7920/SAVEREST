// Stub minimo da API do libnx usada, so para checar sintaxe/tipos e testar a logica em PC
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int32_t s32; typedef int64_t s64;
typedef u32 Result;
#define R_SUCCEEDED(r) ((r)==0)
#define R_FAILED(r) ((r)!=0)
#define R_MODULE(r) ((r)&0x1FF)
#define R_DESCRIPTION(r) (((r)>>9)&0x1FFF)
typedef struct { u64 uid[2]; } AccountUid;
typedef struct { void* p; } AccountProfile;
typedef struct { AccountUid uid; u64 last_edit_timestamp; char nickname[0x20]; u8 pad[0x18]; } AccountProfileBase;
typedef struct AccountUserData AccountUserData;
typedef enum { AccountServiceType_Application=0 } AccountServiceType;
Result accountInitialize(AccountServiceType t); void accountExit(void);
Result accountListAllUsers(AccountUid* uids, s32 max, s32* total);
Result accountGetProfile(AccountProfile* out, AccountUid uid);
Result accountProfileGet(AccountProfile* p, AccountUserData* ud, AccountProfileBase* pb);
void accountProfileClose(AccountProfile* p);
typedef struct { char name[0x200]; char author[0x100]; } NacpLanguageEntry;
typedef struct { NacpLanguageEntry lang[16]; u8 pad[0x100]; u64 save_data_owner_id;
  s64 user_account_save_data_size; s64 user_account_save_data_journal_size;
  s64 device_save_data_size; s64 device_save_data_journal_size; u8 rest[0x1000]; } NacpStruct;
typedef struct { NacpStruct nacp; u8 icon[0x20000]; } NsApplicationControlData;
typedef enum { NsApplicationControlSource_CacheOnly=0, NsApplicationControlSource_Storage=1 } NsApplicationControlSource;
Result nsInitialize(void); void nsExit(void);
Result nsGetApplicationControlData(NsApplicationControlSource s, u64 id, NsApplicationControlData* b, size_t sz, u64* actual);
typedef struct { u32 s; u64 x; } FsFileSystem;
typedef struct { u64 application_id; AccountUid uid; u64 system_save_data_id; u8 save_data_type; u8 save_data_rank; u16 save_data_index; u32 pad_x24; u64 unk_x28; u64 unk_x30; u64 unk_x38; } FsSaveDataAttribute;
typedef struct { s64 save_data_size; s64 journal_size; s64 available_size; u64 owner_id; u32 flags; u8 save_data_space_id; u8 unk; u8 padding[0x1A]; } FsSaveDataCreationInfo;
typedef struct { u32 size; u8 type; u8 padding[0x0B]; } FsSaveDataMetaInfo;
Result fsCreateSaveDataFileSystem(const FsSaveDataAttribute* a, const FsSaveDataCreationInfo* c, const FsSaveDataMetaInfo* m);
Result fsOpen_SaveData(FsFileSystem* out, u64 id, AccountUid uid);
Result fsOpen_DeviceSaveData(FsFileSystem* out, u64 id);
Result fsDeleteSaveDataFileSystemBySaveDataAttribute(int space, const FsSaveDataAttribute* a);
void fsFsClose(FsFileSystem* f);
int fsdevMountDevice(const char* n, FsFileSystem f); int fsdevUnmountDevice(const char* n);
Result fsdevCommitDevice(const char* n);
typedef struct { int x; } PadState;
enum { HidNpadStyleSet_NpadStandard=1 };
enum { HidNpadButton_A=1, HidNpadButton_B=2, HidNpadButton_X=4, HidNpadButton_Y=8, HidNpadButton_L=16, HidNpadButton_R=32,
  HidNpadButton_ZL=64, HidNpadButton_ZR=128, HidNpadButton_Plus=256, HidNpadButton_Minus=512, HidNpadButton_Up=1024, HidNpadButton_Down=2048, HidNpadButton_Left=4096, HidNpadButton_Right=8192, HidNpadButton_StickR=16384 };
void padConfigureInput(int n, int style); void padInitializeDefault(PadState* p); void padUpdate(PadState* p);
u64 padGetButtons(PadState* p); u64 padGetButtonsDown(PadState* p);
void* consoleInit(void* p); void consoleUpdate(void* p); void consoleClear(void); void consoleExit(void* p);
bool appletMainLoop(void);
typedef struct { u8 rk[176]; } Aes128Context;
void aes128ContextCreate(Aes128Context* out, const void* key, bool is_encryptor);
void aes128EncryptBlock(const Aes128Context* ctx, void* dst, const void* src);
void aes128DecryptBlock(const Aes128Context* ctx, void* dst, const void* src);
void svcSleepThread(s64 nano);
typedef enum { NifmServiceType_User = 0 } NifmServiceType;
Result nifmInitialize(NifmServiceType t); void nifmExit(void);
Result socketInitializeDefault(void); void socketExit(void);
