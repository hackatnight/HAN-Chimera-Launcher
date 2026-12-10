/* melonDS Platform.h on the papp SDK: files = stdio on the card, threads/semaphores/mutexes = papp THRD,
   no multiplayer, network, camera, microphone input, AAC or add-ons. Saves are written by main.cpp's save hook. */
extern "C" {
#include "papp/papp.h"
}
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <functional>
#include "Platform.h"
#include "SPI_Firmware.h"

#ifdef __riscv
/* std::filesystem (FATStorage: DLDI / DSi SD images, not used here) links these; newlib on the board lacks them */
extern "C" int dirfd(void*) { return -1; }
extern "C" int chmod(const char*, unsigned) { return -1; }
#endif

extern "C" void hn_nds_save_changed(const unsigned char* data, unsigned len);   /* main.cpp */

namespace melonDS::Platform
{
void SignalStop(StopReason reason, void*) { papp_log("NDS: stop requested (%d)\n", (int)reason); }

struct FileHandle { FILE* f; };

std::string GetLocalFilePath(const std::string& filename) { return filename; }

FileHandle* OpenFile(const std::string& path, FileMode mode)
{
    const char* m;
    bool rd = mode & FileMode::Read, wr = mode & FileMode::Write;
    if (mode & FileMode::Append) m = rd ? "a+b" : "ab";
    else if (rd && wr) m = (mode & FileMode::Preserve) ? "r+b" : "w+b";
    else if (wr) m = (mode & FileMode::Preserve) ? "r+b" : "wb";
    else m = "rb";
    if ((mode & FileMode::NoCreate) || !wr) {
        FILE* t = fopen(path.c_str(), "rb");
        if (!t) return nullptr;
        fclose(t);
    }
    FILE* f = fopen(path.c_str(), m);
    if (!f && wr && (mode & FileMode::Preserve) && !(mode & FileMode::NoCreate)) f = fopen(path.c_str(), "w+b");
    if (!f) return nullptr;
    return new FileHandle{ f };
}
FileHandle* OpenLocalFile(const std::string& path, FileMode mode) { return OpenFile(path, mode); }
bool FileExists(const std::string& name) { FILE* f = fopen(name.c_str(), "rb"); if (f) fclose(f); return f != nullptr; }
bool LocalFileExists(const std::string& name) { return FileExists(name); }
bool CheckFileWritable(const std::string&) { return true; }
bool CheckLocalFileWritable(const std::string&) { return true; }
bool CloseFile(FileHandle* file) { if (!file) return false; int r = fclose(file->f); delete file; return r == 0; }
bool IsEndOfFile(FileHandle* file) { return feof(file->f) != 0; }
bool FileReadLine(char* str, int count, FileHandle* file) { return fgets(str, count, file->f) != nullptr; }
bool FileSeek(FileHandle* file, s64 offset, FileSeekOrigin origin)
{
    int w = origin == FileSeekOrigin::Start ? SEEK_SET : origin == FileSeekOrigin::Current ? SEEK_CUR : SEEK_END;
    return fseek(file->f, (long)offset, w) == 0;
}
void FileRewind(FileHandle* file) { rewind(file->f); }
u64 FileRead(void* data, u64 size, u64 count, FileHandle* file) { return fread(data, (size_t)size, (size_t)count, file->f); }
bool FileFlush(FileHandle* file) { return fflush(file->f) == 0; }
u64 FileWrite(const void* data, u64 size, u64 count, FileHandle* file) { return fwrite(data, (size_t)size, (size_t)count, file->f); }
u64 FileWriteFormatted(FileHandle* file, const char* fmt, ...)
{
    va_list a; va_start(a, fmt); int n = vfprintf(file->f, fmt, a); va_end(a);
    return n < 0 ? 0 : (u64)n;
}
u64 FileLength(FileHandle* file)
{
    long p = ftell(file->f); fseek(file->f, 0, SEEK_END); long n = ftell(file->f); fseek(file->f, p, SEEK_SET);
    return n < 0 ? 0 : (u64)n;
}

void Log(LogLevel level, const char* fmt, ...)
{
    if (level == LogLevel::Debug) return;
    char b[256];
    va_list a; va_start(a, fmt); vsnprintf(b, sizeof b, fmt, a); va_end(a);
    papp_log("NDS: %s", b);
}

/* ── threads ── */
struct Thread { papp_thread_t* t; std::function<void()> fn; };
static int thread_main(void* arg) { static_cast<Thread*>(arg)->fn(); return 0; }
Thread* Thread_Create(std::function<void()> func)
{
    Thread* th = new Thread{ nullptr, std::move(func) };
    papp_thread_cfg_t cfg = {};
    cfg.name = "nds_render";
    cfg.stack_size = 16384;
    cfg.prio = PAPP_PRIO_NORMAL;
    cfg.core = 1;                                   /* melonDS's only thread = the 3D rasterizer: core 1 */
    th->t = papp_thread_create(thread_main, th, &cfg);
    return th;
}
/* HN: engine B 2D worker (GPU_Soft.cpp). Core 1 beside the 3D rasterizer, one priority above it: it must
   start the moment the main thread hands it a scanline, or the main thread waits out a time slice. */
Thread* HN_Thread_Create2D(std::function<void()> func)
{
    Thread* th = new Thread{ nullptr, std::move(func) };
    papp_thread_cfg_t cfg = {};
    cfg.name = "nds_2d";
    cfg.stack_size = 8192;
    cfg.prio = PAPP_PRIO_HIGH;
    cfg.core = 1;
    th->t = papp_thread_create(thread_main, th, &cfg);
    if (!th->t) { delete th; return nullptr; }
    return th;
}
void Thread_Free(Thread* thread) { if (!thread) return; if (thread->t) papp_thread_join(thread->t, PAPP_WAIT_FOREVER, nullptr); delete thread; }
void Thread_Wait(Thread* thread) { papp_thread_join(thread->t, PAPP_WAIT_FOREVER, nullptr); thread->t = nullptr; }

struct Semaphore { papp_sem_t* s; };
Semaphore* Semaphore_Create() { return new Semaphore{ papp_sem_create(0, 0x7FFFFFFF) }; }
void Semaphore_Free(Semaphore* s) { if (s) { papp_sem_destroy(s->s); delete s; } }
void Semaphore_Reset(Semaphore* s) { while (papp_sem_take(s->s, 0)) {} }
void Semaphore_Wait(Semaphore* s) { papp_sem_take(s->s, PAPP_WAIT_FOREVER); }
bool Semaphore_TryWait(Semaphore* s, int timeout_ms) { return papp_sem_take(s->s, (uint32_t)timeout_ms); }
void Semaphore_Post(Semaphore* s, int count) { while (count-- > 0) papp_sem_give(s->s); }

struct Mutex { papp_mutex_t* m; };
Mutex* Mutex_Create() { return new Mutex{ papp_mutex_create(false) }; }
void Mutex_Free(Mutex* m) { if (m) { papp_mutex_destroy(m->m); delete m; } }
void Mutex_Lock(Mutex* m) { papp_mutex_lock(m->m); }
void Mutex_Unlock(Mutex* m) { papp_mutex_unlock(m->m); }
bool Mutex_TryLock(Mutex* m) { return papp_mutex_trylock(m->m, 0); }

void Sleep(u64 usecs) { papp_delay_ms((uint32_t)((usecs + 999) / 1000)); }

/* ── saves ── */
void WriteNDSSave(const u8* savedata, u32 savelen, u32, u32, void*) { hn_nds_save_changed(savedata, savelen); }
void WriteGBASave(const u8*, u32, u32, u32, void*) {}
void WriteFirmware(const Firmware&, u32, u32, void*) {}        /* firmware settings stay as loaded */
void WriteDateTime(int, int, int, int, int, int, void*) {}

/* ── not on this board ── */
void MP_Begin(void*) {}
void MP_End(void*) {}
int MP_SendPacket(u8*, int, u64, void*) { return 0; }
int MP_RecvPacket(u8*, u64*, void*) { return 0; }
int MP_SendCmd(u8*, int, u64, void*) { return 0; }
int MP_SendReply(u8*, int, u64, u16, void*) { return 0; }
int MP_SendAck(u8*, int, u64, void*) { return 0; }
int MP_RecvHostPacket(u8*, u64*, void*) { return 0; }
u16 MP_RecvReplies(u8*, u64, u16, void*) { return 0; }
int Net_SendPacket(u8*, int, void*) { return 0; }
int Net_RecvPacket(u8*, void*) { return 0; }
void Camera_Start(int, void*) {}
void Camera_Stop(int, void*) {}
void Camera_CaptureFrame(int, u32* frame, int width, int height, bool, void*) { memset(frame, 0, (size_t)width * height * 2); }
void Mic_Start(void*) {}
void Mic_Stop(void*) {}
int Mic_ReadInput(s16* data, int maxlength, void*) { memset(data, 0, (size_t)maxlength * 2); return maxlength; }
AACDecoder* AAC_Init() { return nullptr; }
void AAC_DeInit(AACDecoder*) {}
bool AAC_Configure(AACDecoder*, int, int) { return false; }
bool AAC_DecodeFrame(AACDecoder*, const void*, int, void*, int) { return false; }
bool Addon_KeyDown(KeyType, void*) { return false; }
void Addon_RumbleStart(u32, void*) {}
void Addon_RumbleStop(void*) {}
float Addon_MotionQuery(MotionQueryType, void*) { return 0.f; }
DynamicLibrary* DynamicLibrary_Load(const char*) { return nullptr; }
void DynamicLibrary_Unload(DynamicLibrary*) {}
void* DynamicLibrary_LoadFunction(DynamicLibrary*, const char*) { return nullptr; }
}
