#define _CRT_SECURE_NO_WARNINGS
#include "runtime/audio_win32.h"
#include "runtime/alloc.h"
#include "runtime/mem.h"
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUDIO_STACK_TOP   0x1EA00000u
#define AUDIO_IOBUF_VA    0x1F200000u
#define AUDIO_PCM_VA_BASE 0x1F201000u
#define AUDIO_FRAMES      1024u
#define AUDIO_BYTES       (AUDIO_FRAMES * 4u)
#define NUM_WAVE_HDRS     4

static CRITICAL_SECTION g_aud_cs;
static int g_aud_cs_init = 0;
static volatile int g_aud_running = 0;
static HANDLE g_aud_thread = NULL;
static HWAVEOUT g_waveout = NULL;
static WAVEHDR g_hdrs[NUM_WAVE_HDRS];
static uint8_t g_host_pcm[NUM_WAVE_HDRS][AUDIO_BYTES];
static HANDLE g_wave_ev = NULL;

static uint8_t *g_guest_mem = NULL;
static uint32_t g_render_proc = 0;
static uint32_t g_render_ctx = 0;
static double g_sample_rate = 44100.0;
static char g_wav_capture[MAX_PATH] = {0};
static FILE *g_wav_fp = NULL;
static uint32_t g_wav_bytes = 0;

void audio_win32_set_capture(const char *wav_path) {
    if (wav_path && *wav_path) snprintf(g_wav_capture, sizeof(g_wav_capture), "%s", wav_path);
}

static void init_aud_cs(void) {
    if (!g_aud_cs_init) {
        InitializeCriticalSection(&g_aud_cs);
        g_aud_cs_init = 1;
    }
}

static void write_wav_header(FILE *fp, uint32_t sr, uint32_t data_bytes) {
    uint8_t hdr[44];
    memcpy(hdr + 0, "RIFF", 4);
    uint32_t riff_sz = 36u + data_bytes; memcpy(hdr + 4, &riff_sz, 4);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    uint32_t fmt_sz = 16; memcpy(hdr + 16, &fmt_sz, 4);
    uint16_t pcm = 1, ch = 2, align = 4, bps = 16;
    uint32_t byte_rate = sr * 4u;
    memcpy(hdr + 20, &pcm, 2); memcpy(hdr + 22, &ch, 2);
    memcpy(hdr + 24, &sr, 4);  memcpy(hdr + 28, &byte_rate, 4);
    memcpy(hdr + 32, &align, 2); memcpy(hdr + 34, &bps, 2);
    memcpy(hdr + 36, "data", 4);
    memcpy(hdr + 40, &data_bytes, 4);
    fseek(fp, 0, SEEK_SET);
    fwrite(hdr, 1, 44, fp);
}

static DWORD WINAPI audio_pump_thread(LPVOID unused) {
    (void)unused;
    Cpu ac;
    memset(&ac, 0, sizeof(ac));

    uint32_t io_data_va = AUDIO_IOBUF_VA;
    uint32_t pcm_va = AUDIO_PCM_VA_BASE;
    uint32_t flags_va = AUDIO_IOBUF_VA + 64u;
    uint32_t ts_va = AUDIO_IOBUF_VA + 128u;
    memset(g_guest_mem + io_data_va, 0, 256);

    int hdr_cursor = 0;
    while (g_aud_running) {
        int pumped = 0;
        for (int n = 0; n < NUM_WAVE_HDRS; n++) {
            int i = hdr_cursor;
            if (!g_aud_running) break;
            if ((g_hdrs[i].dwFlags & WHDR_INQUEUE) != 0) break; /* strict FIFO submit order */
            {
                memset(g_guest_mem + pcm_va, 0, AUDIO_BYTES);
                st4(g_guest_mem, io_data_va + 0, 1u);           /* mNumberBuffers */
                st4(g_guest_mem, io_data_va + 4, 2u);           /* mNumberChannels */
                st4(g_guest_mem, io_data_va + 8, AUDIO_BYTES);  /* mDataByteSize */
                st4(g_guest_mem, io_data_va + 12, pcm_va);      /* mData */
                st4(g_guest_mem, flags_va, 0u);

                if (g_render_proc && g_guest_mem) {
                    memset(&ac, 0, sizeof(ac));
                    ac.sp = AUDIO_STACK_TOP - 64u;
                    st4(g_guest_mem, ac.sp + 0, AUDIO_FRAMES);  /* inNumberFrames */
                    st4(g_guest_mem, ac.sp + 4, io_data_va);    /* ioData */
                    ac.r0 = g_render_ctx;
                    ac.r1 = flags_va;
                    ac.r2 = ts_va;
                    ac.r3 = 0u;
                    ac.lr = 0u;
                    call_indirect(&ac, g_guest_mem, g_render_proc);
                }

                memcpy(g_host_pcm[i], g_guest_mem + pcm_va, AUDIO_BYTES);
                if (g_wav_fp) {
                    fwrite(g_host_pcm[i], 1, AUDIO_BYTES, g_wav_fp);
                    g_wav_bytes += AUDIO_BYTES;
                }
                if (g_waveout) {
                    MMRESULT mr = waveOutWrite(g_waveout, &g_hdrs[i], sizeof(WAVEHDR));
                    if (mr != MMSYSERR_NOERROR) {
                        Sleep(2);
                    }
                }
                hdr_cursor = (hdr_cursor + 1) % NUM_WAVE_HDRS;
                pumped = 1;
            }
        }
        if (!pumped) {
            if (g_wave_ev) WaitForSingleObject(g_wave_ev, 10);
            else Sleep(5);
        }
    }
    return 0;
}

static void start_audio_pump(void) {
    init_aud_cs();
    EnterCriticalSection(&g_aud_cs);
    if (g_aud_running) {
        LeaveCriticalSection(&g_aud_cs);
        return;
    }
    WAVEFORMATEX wfx = {0};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = (DWORD)g_sample_rate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * 4u;

    g_wave_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (waveOutOpen(&g_waveout, WAVE_MAPPER, &wfx, (DWORD_PTR)g_wave_ev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        g_waveout = NULL; /* Still pump mixer cleanly in silent/headless environments */
    }
    memset(g_hdrs, 0, sizeof(g_hdrs));
    memset(g_host_pcm, 0, sizeof(g_host_pcm));
    for (int i = 0; i < NUM_WAVE_HDRS; i++) {
        g_hdrs[i].lpData = (LPSTR)g_host_pcm[i];
        g_hdrs[i].dwBufferLength = AUDIO_BYTES;
        if (g_waveout) waveOutPrepareHeader(g_waveout, &g_hdrs[i], sizeof(WAVEHDR));
    }
    if (g_wav_capture[0] && !g_wav_fp) {
        g_wav_fp = fopen(g_wav_capture, "wb");
        if (g_wav_fp) write_wav_header(g_wav_fp, (uint32_t)g_sample_rate, 0);
    }
    g_aud_running = 1;
    g_aud_thread = CreateThread(NULL, 0, audio_pump_thread, NULL, 0, NULL);
    if (g_aud_thread) {
        SetThreadPriority(g_aud_thread, THREAD_PRIORITY_ABOVE_NORMAL);
    }
    LeaveCriticalSection(&g_aud_cs);
}

void audio_win32_shutdown(void) {
    if (!g_aud_cs_init) return;
    EnterCriticalSection(&g_aud_cs);
    g_aud_running = 0;
    if (g_wave_ev) SetEvent(g_wave_ev);
    HANDLE th = g_aud_thread;
    g_aud_thread = NULL;
    LeaveCriticalSection(&g_aud_cs);
    if (th) {
        WaitForSingleObject(th, 2000);
        CloseHandle(th);
    }
    if (g_waveout) {
        waveOutReset(g_waveout);
        for (int i = 0; i < NUM_WAVE_HDRS; i++) {
            waveOutUnprepareHeader(g_waveout, &g_hdrs[i], sizeof(WAVEHDR));
        }
        waveOutClose(g_waveout);
        g_waveout = NULL;
    }
    if (g_wave_ev) { CloseHandle(g_wave_ev); g_wave_ev = NULL; }
    if (g_wav_fp) {
        write_wav_header(g_wav_fp, (uint32_t)g_sample_rate, g_wav_bytes);
        fclose(g_wav_fp);
        g_wav_fp = NULL;
    }
}

int audio_win32_dispatch(Cpu *c, uint8_t *mem, const char *sym) {
    g_guest_mem = mem;
    if (strcmp(sym, "_AudioSessionInitialize") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioSessionSetActive") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioSessionSetProperty") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioSessionAddPropertyListener") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioSessionRemovePropertyListenerWithUserData") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioSessionGetProperty") == 0) {
        uint32_t prop_id = c->r0;
        uint32_t sz_va = c->r1;
        uint32_t data_va = c->r2;
        if (prop_id == 0x63687372u /* 'chsr' kAudioSessionProperty_CurrentHardwareSampleRate */ && data_va) {
            uint64_t fbits = f64_to_u64(g_sample_rate);
            st8(mem, data_va, fbits);
            if (sz_va) st4(mem, sz_va, 8u);
        } else if (prop_id == 0x63686264u /* 'chbd' kAudioSessionProperty_CurrentHardwareIOBufferDuration */ && data_va) {
            /* Float32 seconds per hardware render callback buffer; the Vox voice engine
             * converts this into the Q14 pitch/volume smoothing rate. Returning integer
             * bits here collapsed the float to ~0 and froze voice pitch at its start value. */
            float dur = (float)AUDIO_FRAMES / (float)(g_sample_rate > 1.0 ? g_sample_rate : 44100.0);
            uint32_t bits;
            memcpy(&bits, &dur, sizeof(bits));
            st4(mem, data_va, bits);
            if (sz_va) st4(mem, sz_va, 4u);
        } else if (data_va && sz_va && ld4(mem, sz_va) >= 4u) {
            st4(mem, data_va, 1u);
        }
        c->r0 = 0;
        return 1;
    }
    if (strcmp(sym, "_AudioComponentFindNext") == 0) { c->r0 = 0x11110001u; return 1; }
    if (strcmp(sym, "_AudioComponentInstanceNew") == 0) {
        if (c->r1) st4(mem, c->r1, 0x22220001u);
        c->r0 = 0;
        return 1;
    }
    if (strcmp(sym, "_AudioComponentInstanceDispose") == 0) { audio_win32_shutdown(); c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioUnitSetProperty") == 0) {
        uint32_t prop = c->r1;
        uint32_t data_va = ld4(mem, c->sp + 0u);
        uint32_t data_sz = ld4(mem, c->sp + 4u);
        if (prop == 0x17u /* kAudioUnitProperty_SetRenderCallback */ && data_va && data_sz >= 8u) {
            g_render_proc = ld4(mem, data_va + 0u);
            g_render_ctx  = ld4(mem, data_va + 4u);
        } else if (prop == 8u /* StreamFormat */ && data_va && data_sz >= 8u) {
            double sr = u64_to_f64(ld8(mem, data_va));
            if (sr >= 8000.0 && sr <= 96000.0) g_sample_rate = sr;
        }
        c->r0 = 0;
        return 1;
    }
    if (strcmp(sym, "_AudioUnitInitialize") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioUnitUninitialize") == 0) { c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioOutputUnitStart") == 0) { start_audio_pump(); c->r0 = 0; return 1; }
    if (strcmp(sym, "_AudioOutputUnitStop") == 0) { audio_win32_shutdown(); c->r0 = 0; return 1; }
    return 0;
}
