/**
 * dummy_target.c - a stand-in for Telegram.exe in the patcher's tests.
 *
 * Built as a small exe with a 0x1FC3000-byte executable .gate section.
 * make_dummy.py then copies the real gate functions out of a genuine
 * Telegram.exe into it at their real RVAs and stamps the PE header with that
 * build's TimeDateStamp and SizeOfImage. A process started from the result
 * holds the genuine bytes at module base + RVA, which is all the patcher
 * looks at; nothing of Telegram itself runs.
 *
 * usage: Telegram.exe [hammer|idle]   (exits after 12 s)
 *
 * With no argument it prints one line per stage: the verdict of every gate on
 * a restricted fake peer, and the worker threads' tally of dispatcher calls.
 * For a restricted peer, chan, chat, user and peer read 0 and msg reads 1.
 * Fully patched, the opposite.
 *
 * "hammer" runs the worker threads and prints no stage line; "idle" does
 * neither, for stand-ins whose gates were deliberately damaged.
 *
 * Build with -DVENDOR_STANDIN to model the vendor release, whose
 * PeerData::allowsForwarding has the three type tests inlined and whose
 * message-level gate is forbidsSaving.
 */

#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#pragma section(".gate", read, execute)
// clang-cl emits .gate without the execute bit even with the pragma above,
// and lld-link keeps it that way, so the first call into it faults. Say it
// for the linker as well.
#pragma comment(linker, "/section:.gate,ER")
#if defined(__clang__)
__attribute__((used))    // otherwise clang drops the array and lld-link the section
#endif
__declspec(allocate(".gate")) static const unsigned char g_gate[0x1FC3000] = { 0 };

#ifdef VENDOR_STANDIN
// RVAs in the vendor 7.3.3 Release build
#define RVA_PEER_ALLOWS   0x01675EA0     // every peer type, inlined
#define RVA_ITEM_FORBIDS  0x01F04E60     // HistoryItem::forbidsSaving
#define RVA_FIRST_SITE    RVA_PEER_ALLOWS
#define RVA_PLANT_CHECK   0x01F04E60     // a planted function no test tampers with
#define ITEM_SIZE         0x70           // reads _media at +0x60; 0 here
#else
// RVAs in the analysed 7.3.3 MinSizeRel build
#define RVA_CHANNEL_ALLOWS 0x015D0EF8
#define RVA_CHAT_ALLOWS    0x0159A958
#define RVA_USER_ALLOWS    0x017E4F6C
#define RVA_PEER_ALLOWS    0x016C2CE4
#define RVA_ITEM_FORBIDS   0x01FC1368     // HistoryItem::forbidsForward
#define RVA_FIRST_SITE     RVA_CHANNEL_ALLOWS
#define RVA_PLANT_CHECK    0x016C2FD8     // PeerData::asChannel
#define ITEM_SIZE          0x30
#endif

// threads that call the dispatcher without pausing, so a patch has to land
// while the gate is in use
#define WORKERS 4

typedef bool (__fastcall* gate_fn)(const void* self);

// what each getter reads: the type tag at +0x0E and one flag word
static uint8_t g_channel[0x200];   // ChannelData, bit 20 at +0x1E8
static uint8_t g_chat[0x300];      // ChatData,    bit 8  at +0x280
static uint8_t g_user[0x220];      // UserData,    bit 29 at +0x218
static uint8_t g_item[ITEM_SIZE];  // HistoryItem, bit 17 at +0x28

static gate_fn g_peer_allows;
static HANDLE g_workers[WORKERS];
static volatile LONG g_stop;
static volatile LONG g_restricted;
static volatile LONG g_allowed;

static void put_u32(uint8_t* obj, size_t offset, uint32_t value)
{
    memcpy(obj + offset, &value, sizeof(value));
}

// says where a fault happened, as an offset from the module base, and ends
// the process without a crash dialog
static LONG CALLBACK report_crash(EXCEPTION_POINTERS* info)
{
    DWORD64 base = (DWORD64)GetModuleHandleW(NULL);
    MEMORY_BASIC_INFORMATION mbi;
    memset(&mbi, 0, sizeof(mbi));
    VirtualQuery((LPCVOID)info->ContextRecord->Rip, &mbi, sizeof(mbi));
    fprintf(stderr, "crash: code %08lX, %s at base+%llX (accessing %016llX); that page: state %lX protect %lX type %lX\n",
            (unsigned long)info->ExceptionRecord->ExceptionCode,
            info->ExceptionRecord->ExceptionInformation[0] == 8 ? "instruction fetch"
                                                                 : info->ExceptionRecord->ExceptionInformation[0] == 1 ? "write" : "read",
            (unsigned long long)(info->ContextRecord->Rip - base),
            (unsigned long long)info->ExceptionRecord->ExceptionInformation[1],
            (unsigned long)mbi.State, (unsigned long)mbi.Protect, (unsigned long)mbi.Type);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

// hammers the dispatcher so the patch lands while the gate is in use
static DWORD WINAPI worker_main(void* arg)
{
    (void)arg;
    while (!g_stop) {
        if (g_peer_allows(g_channel)) {
            InterlockedIncrement(&g_allowed);
        } else {
            InterlockedIncrement(&g_restricted);
        }
    }
    return 0;
}

static int allows(const uint8_t* base, uint32_t rva, const void* peer)
{
    return ((gate_fn)(base + rva))(peer) ? 1 : 0;
}

// protection and type of the page that holds the build's first patch site
static void describe_page(uint8_t* base, DWORD* protect, DWORD* type)
{
    MEMORY_BASIC_INFORMATION mbi;

    if (VirtualQuery(base + RVA_FIRST_SITE, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        *protect = mbi.Protect;
        *type = mbi.Type;
    } else {
        *protect = 0;
        *type = 0;
    }
}

static void print_stage(const char* stage, uint8_t* base)
{
    DWORD protect = 0, type = 0;

#ifdef VENDOR_STANDIN
    int chan = allows(base, RVA_PEER_ALLOWS, g_channel);
    int chat = allows(base, RVA_PEER_ALLOWS, g_chat);
    int user = allows(base, RVA_PEER_ALLOWS, g_user);
#else
    int chan = allows(base, RVA_CHANNEL_ALLOWS, g_channel);
    int chat = allows(base, RVA_CHAT_ALLOWS, g_chat);
    int user = allows(base, RVA_USER_ALLOWS, g_user);
#endif
    int peer = g_peer_allows(g_channel) ? 1 : 0;
    int msg = allows(base, RVA_ITEM_FORBIDS, g_item);

    describe_page(base, &protect, &type);
    printf("stage=%s chan=%d chat=%d user=%d peer=%d msg=%d worker_restricted=%ld worker_allowed=%ld"
           " protect=%lX type=%lX\n",
           stage, chan, chat, user, peer, msg, g_restricted, g_allowed,
           (unsigned long)protect, (unsigned long)type);
    fflush(stdout);
}

int main(int argc, char** argv)
{
    uint8_t* base = (uint8_t*)GetModuleHandleW(NULL);
    // no argument: stage lines and worker threads. "hammer": worker threads
    // only. "idle": neither, for stand-ins whose gates were damaged.
    bool stages = argc == 1;
    bool hammer = argc > 1 && argv[1] != NULL && strcmp(argv[1], "hammer") == 0;
    int workers = (stages || hammer) ? WORKERS : 0;
    int i;

    AddVectoredExceptionHandler(1, report_crash);

#ifdef VENDOR_STANDIN
    const uint8_t first[] = { 0x40, 0x53 };    // push rbx, the prologue of forbidsSaving
#else
    const uint8_t first[] = { 0x33, 0xC0 };    // xor eax,eax, the prologue of asChannel
#endif
    if (base[RVA_PLANT_CHECK] != first[0] || base[RVA_PLANT_CHECK + 1] != first[1]) {
        fprintf(stderr, "the gate bytes were not planted; run make_dummy.py on this exe\n");
        return 2;
    }

    g_channel[0x0E] = 2;                 // a channel, NoForwards set
    put_u32(g_channel, 0x1E8, 1u << 20);
    g_chat[0x0E] = 1;                    // a basic group
    put_u32(g_chat, 0x280, 1u << 8);
    g_user[0x0E] = 0;                    // a user, NoForwardsMyEnabled set
    put_u32(g_user, 0x218, 1u << 29);
    put_u32(g_item, 0x28, 1u << 17);     // a message carrying NoForwards
    g_peer_allows = (gate_fn)(base + RVA_PEER_ALLOWS);

    printf("pid=%lu base=%llX\n", GetCurrentProcessId(), (unsigned long long)(uintptr_t)base);
    fflush(stdout);

    for (i = 0; i < workers; i++) {
        g_workers[i] = CreateThread(NULL, 0, worker_main, NULL, 0, NULL);
        if (!g_workers[i]) {
            fprintf(stderr, "CreateThread failed\n");
            return 2;
        }
    }

    if (stages) {
        print_stage("before", base);
        Sleep(6000);
        print_stage("mid", base);
        Sleep(6000);
        print_stage("after", base);
    } else {
        Sleep(12000);
    }

    g_stop = 1;
    for (i = 0; i < workers; i++) {
        WaitForSingleObject(g_workers[i], 2000);
        CloseHandle(g_workers[i]);
    }
    return 0;
}
