// r8600_iq.c — stream raw I/Q from the Icom IC-R8600 [I/Q OUT] port via libusb.
//
// Reference implementation of the protocol in ../../README.md. Loads the FX2
// firmware, brings up the streaming personality, sends the CI-V startup, then
// streams 16-bit little-endian interleaved I/Q to STDOUT (sync markers stripped
// and I/Q aligned). Stats go to STDERR.
//
//   Build:  cc -O2 r8600_iq.c -o r8600_iq $(pkg-config --libs --cflags libusb-1.0)
//   Run:    ./r8600_iq -f 100000000 -r 5.12M -g 255 ../../firmware/spt_seq.json > iq.raw
//           ./r8600_iq -f 1090000000 -r 5.12M | your_dsp        # e.g. ADS-B
//
// Portable to macOS/Windows too (libusb). Ported from a working native-macOS
// implementation. Verified end-to-end against a real IC-R8600 (via libusb on macOS;
// the libusb API is identical on Linux): clean I/Q pairs, markers stripped, 0
// realignments. Please still report issues — this is a community reference.
//
// Not affiliated with Icom. Interop only; no radio firmware is modified.

#include <libusb.h>   // if this isn't found, try <libusb-1.0/libusb.h> or fix -I
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <signal.h>

#define VID 0x0C26
#define PID_LOADER 0x0022
#define PID_STREAM 0x0023
#define EP_OUT 0x02
#define EP_ACK 0x88
#define EP_IQ  0x86
#define NBUF   16
#define BUFSZ  (256 * 1024)

static volatile int running = 1;
static void on_sigint(int _) { (void)_; running = 0; }

// ---- firmware sequence (spt_seq.json) -------------------------------------
typedef struct { int wValue; unsigned char *data; int len; } rec_t;

static int hexval(int c){ if(c>='0'&&c<='9')return c-'0'; if(c>='a'&&c<='f')return c-'a'+10;
                          if(c>='A'&&c<='F')return c-'A'+10; return -1; }

// Minimal parser for [{"wValue": N, "data": "hex"}, ...]
static rec_t *load_seq(const char *path, int *count) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return NULL; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *t = malloc(sz + 1); fread(t, 1, sz, f); t[sz] = 0; fclose(f);

    rec_t *recs = calloc(64, sizeof(rec_t)); int cap = 64, n = 0;
    char *p = t;
    while ((p = strstr(p, "\"wValue\""))) {
        p = strchr(p, ':'); if (!p) break; p++;
        int wv = (int)strtol(p, &p, 0);
        char *dp = strstr(p, "\"data\""); if (!dp) break;
        dp = strchr(dp, ':'); if (!dp) break; dp = strchr(dp, '"'); if (!dp) break; dp++;
        char *end = strchr(dp, '"'); if (!end) break;
        int hexlen = (int)(end - dp), blen = hexlen / 2;
        unsigned char *b = malloc(blen);
        for (int i = 0; i < blen; i++) b[i] = (hexval(dp[i*2]) << 4) | hexval(dp[i*2+1]);
        if (n == cap) { cap *= 2; recs = realloc(recs, cap * sizeof(rec_t)); }
        recs[n].wValue = wv; recs[n].data = b; recs[n].len = blen; n++;
        p = end;
    }
    free(t); *count = n; return recs;
}

// ---- device helpers -------------------------------------------------------
static libusb_device_handle *open_pid(libusb_context *ctx, int pid) {
    libusb_device **list; int cnt = libusb_get_device_list(ctx, &list);
    libusb_device_handle *h = NULL;
    for (int i = 0; i < cnt; i++) {
        struct libusb_device_descriptor d;
        if (libusb_get_device_descriptor(list[i], &d) == 0 &&
            d.idVendor == VID && d.idProduct == pid) {
            if (libusb_open(list[i], &h) == 0) break; h = NULL;
        }
    }
    libusb_free_device_list(list, 1);
    return h;
}

static int load_firmware(libusb_context *ctx, const char *seqpath) {
    int n; rec_t *seq = load_seq(seqpath, &n);
    if (!seq || n == 0) return -1;
    libusb_device_handle *h = open_pid(ctx, PID_LOADER);
    if (!h) { // maybe already streaming?
        if ((h = open_pid(ctx, PID_STREAM))) { libusb_close(h); fprintf(stderr, "already in stream mode\n"); return 0; }
        fprintf(stderr, "loader device (0x0022) not found\n"); return -1;
    }
    fprintf(stderr, "downloading %d firmware records...\n", n);
    for (int i = 0; i < n; i++)   // 0x40/0xA0 = EZ-USB RAM write; last one re-enumerates (may error — ok)
        libusb_control_transfer(h, 0x40, 0xA0, seq[i].wValue, 0, seq[i].data, seq[i].len, 2000);
    libusb_close(h);
    for (int i = 0; i < 50; i++) { // poll for 0x0023
        usleep(200000);
        libusb_device_handle *s = open_pid(ctx, PID_STREAM);
        if (s) { libusb_close(s); fprintf(stderr, "re-enumerated as 0x0023\n"); return 0; }
    }
    fprintf(stderr, "0x0023 did not appear\n"); return -1;
}

// ---- CI-V -----------------------------------------------------------------
static void civ(libusb_device_handle *h, const unsigned char *pl, int n) {
    unsigned char f[64]; int k = 0;
    f[k++]=0xFE; f[k++]=0xFE; f[k++]=0x96; f[k++]=0xE0;
    memcpy(f+k, pl, n); k += n; f[k++]=0xFD;
    if (k & 1) f[k++]=0xFF;
    int done; libusb_bulk_transfer(h, EP_OUT, f, k, &done, 1500);
    unsigned char ack[64]; libusb_bulk_transfer(h, EP_ACK, ack, sizeof ack, &done, 1500);
}
static void freq_bcd(uint64_t hz, unsigned char o[5]) {
    unsigned char d[10]; for (int i=0;i<10;i++){ d[i]=hz%10; hz/=10; }
    for (int i=0;i<5;i++) o[i] = (d[i*2+1]<<4) | d[i*2];
}
static unsigned char rate_code(const char *s) {
    if (!strcmp(s,"5.12M"))return 0x01; if(!strcmp(s,"3.84M"))return 0x02;
    if (!strcmp(s,"1.92M"))return 0x03; if(!strcmp(s,"960k"))return 0x04;
    if (!strcmp(s,"480k")) return 0x05; if(!strcmp(s,"240k"))return 0x06;
    return 0x01;
}

// ---- I/Q alignment (see README Phase 4) -----------------------------------
static int    have_carry = 0; static unsigned char carry_byte;
static int    aligned = 0, in_marker = 0;
static long   out_count = 0;         // total int16 written; even index = I
static long   resyncs = 0, markers = 0, samples = 0;

static inline void handle_sample(int16_t v) {
    if ((uint16_t)v == 0x8000) { in_marker = 1; markers++; return; } // drop marker sample
    if (in_marker) {
        in_marker = 0;                                 // this real sample is an I
        if (!aligned) aligned = 1;                     // first ever lock
        else if (out_count & 1) {                      // drifted: I would land on a Q slot
            int16_t pad = 0; fwrite(&pad, 2, 1, stdout); out_count++; resyncs++;
        }
    }
    if (!aligned) return;                              // discard until the first marker
    fwrite(&v, 2, 1, stdout); out_count++; samples++;
}
static void process_iq(const unsigned char *b, int n) {
    int i = 0;
    if (have_carry) { if (n < 1) return;
        handle_sample((int16_t)((uint16_t)carry_byte | ((uint16_t)b[0] << 8))); i = 1; have_carry = 0; }
    while (i + 1 < n) { handle_sample((int16_t)((uint16_t)b[i] | ((uint16_t)b[i+1] << 8))); i += 2; }
    if (i == n - 1) { carry_byte = b[i]; have_carry = 1; }
}

// ---- async transport ------------------------------------------------------
static void LIBUSB_CALL iq_cb(struct libusb_transfer *t) {
    if (t->status == LIBUSB_TRANSFER_COMPLETED && t->actual_length > 0)
        process_iq(t->buffer, t->actual_length);
    if (running) libusb_submit_transfer(t);
}

int main(int argc, char **argv) {
    uint64_t freq = 100000000; const char *rate = "5.12M"; int gain = 255, preamp = 1, atten = 0;
    const char *seqpath = "../../firmware/spt_seq.json";
    int c;
    while ((c = getopt(argc, argv, "f:r:g:pa")) != -1) switch (c) {
        case 'f': freq = strtoull(optarg, 0, 10); break;
        case 'r': rate = optarg; break;
        case 'g': gain = atoi(optarg); break;
        case 'p': preamp = 0; break;              // -p disables preamp
        case 'a': atten = 10; break;              // -a enables 10 dB atten
    }
    if (optind < argc) seqpath = argv[optind];

    signal(SIGINT, on_sigint);
    libusb_context *ctx; libusb_init(&ctx);

    if (!open_pid(ctx, PID_STREAM))                 // load firmware unless already up
        if (load_firmware(ctx, seqpath) != 0) return 1;

    libusb_device_handle *h = open_pid(ctx, PID_STREAM);
    if (!h) { fprintf(stderr, "open 0x0023 failed\n"); return 1; }
    libusb_set_auto_detach_kernel_driver(h, 1);
    libusb_set_configuration(h, 1);
    if (libusb_claim_interface(h, 0) != 0) { fprintf(stderr, "claim interface failed (permissions? udev rule?)\n"); return 1; }

    // CI-V startup — order matters; RF gain MAX or the stream is all zeros.
    unsigned char fb[5]; freq_bcd(freq, fb);
    unsigned char c_off[]={0x1A,0x13,0x01,0x00}, c_mode[]={0x1A,0x13,0x00,0x01};
    unsigned char c_freq[6]={0x05,fb[0],fb[1],fb[2],fb[3],fb[4]};
    unsigned char c_att[]={0x11,(unsigned char)((atten/10)<<4)}, c_ant[]={0x12,0x00};
    unsigned char c_gain[]={0x14,0x02,(unsigned char)(gain/100),(unsigned char)(((gain%100)/10)<<4|(gain%10))};
    unsigned char c_pre[]={0x16,0x02,(unsigned char)preamp}, c_ipp[]={0x16,0x65,0x00}, c_pre2[]={0x1A,0x13,0x02,0x01};
    unsigned char c_on[]={0x1A,0x13,0x01,0x01,0x00,rate_code(rate)};
    civ(h,c_off,4); civ(h,c_mode,4); civ(h,c_freq,6); civ(h,c_att,2); civ(h,c_ant,2);
    civ(h,c_gain,4); civ(h,c_pre,3); civ(h,c_ipp,3); civ(h,c_pre2,4); civ(h,c_on,6);
    fprintf(stderr, "streaming %s @ %llu Hz, gain %d -> stdout (Ctrl-C to stop)\n", rate, (unsigned long long)freq, gain);

    struct libusb_transfer *xf[NBUF];
    for (int i = 0; i < NBUF; i++) {
        xf[i] = libusb_alloc_transfer(0);
        libusb_fill_bulk_transfer(xf[i], h, EP_IQ, malloc(BUFSZ), BUFSZ, iq_cb, NULL, 1000);
        libusb_submit_transfer(xf[i]);
    }
    while (running) { struct timeval tv = {0, 100000}; libusb_handle_events_timeout(ctx, &tv); }

    // Stop: I/Q OFF, cancel in-flight reads, drain.
    civ(h, c_off, 4); unsigned char c_exit[]={0x1A,0x13,0x00,0x00}; civ(h, c_exit, 4);
    for (int i = 0; i < NBUF; i++) libusb_cancel_transfer(xf[i]);
    for (int i = 0; i < 20; i++) { struct timeval tv={0,50000}; libusb_handle_events_timeout(ctx, &tv); }
    fprintf(stderr, "\nstopped: %ld samples, %ld markers, %ld resyncs\n", samples/2, markers/2, resyncs);
    libusb_release_interface(h, 0); libusb_close(h); libusb_exit(ctx);
    return 0;
}
