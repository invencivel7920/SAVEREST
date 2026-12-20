// AES-128 por software, so para os testes em PC (no console o libnx usa hardware).
#include <switch.h>
#include <string.h>

static u8 sbox[256], isbox[256];
static int inited = 0;
static u8 rotl8(u8 x, int s) { return (u8)((x << s) | (x >> (8 - s))); }
static u8 xt(u8 x) { return (u8)((x << 1) ^ ((x >> 7) * 0x1b)); }
static u8 mul(u8 a, u8 b) { u8 r = 0; while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; } return r; }

static void init(void)
{
    if (inited) return;
    u8 p = 1, q = 1;
    do {
        p = (u8)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));
        q ^= (u8)(q << 1); q ^= (u8)(q << 2); q ^= (u8)(q << 4);
        if (q & 0x80) q ^= 0x09;
        u8 x = (u8)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4));
        sbox[p] = (u8)(x ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) isbox[sbox[i]] = (u8)i;
    inited = 1;
}

void aes128ContextCreate(Aes128Context* out, const void* key, bool is_encryptor)
{
    (void)is_encryptor;
    init();
    u8* rk = out->rk;
    memcpy(rk, key, 16);
    u8 rcon = 1;
    for (int i = 16; i < 176; i += 4) {
        u8 t[4];
        memcpy(t, rk + i - 4, 4);
        if (i % 16 == 0) {
            u8 tmp = t[0];
            t[0] = (u8)(sbox[t[1]] ^ rcon); t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[tmp];
            rcon = xt(rcon);
        }
        for (int j = 0; j < 4; j++) rk[i + j] = (u8)(rk[i - 16 + j] ^ t[j]);
    }
}

static void addrk(u8* s, const u8* rk) { for (int i = 0; i < 16; i++) s[i] ^= rk[i]; }
static void sub(u8* s, const u8* box) { for (int i = 0; i < 16; i++) s[i] = box[s[i]]; }
static void shift(u8* s, int inv)
{
    u8 o[16]; memcpy(o, s, 16);
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        if (!inv) s[r + 4 * c] = o[r + 4 * ((c + r) % 4)];
        else      s[r + 4 * ((c + r) % 4)] = o[r + 4 * c];
    }
}
static void mix(u8* s, int inv)
{
    for (int c = 0; c < 4; c++) {
        u8* a = s + 4 * c; u8 b[4]; memcpy(b, a, 4);
        if (!inv) {
            a[0] = (u8)(mul(b[0], 2) ^ mul(b[1], 3) ^ b[2] ^ b[3]);
            a[1] = (u8)(b[0] ^ mul(b[1], 2) ^ mul(b[2], 3) ^ b[3]);
            a[2] = (u8)(b[0] ^ b[1] ^ mul(b[2], 2) ^ mul(b[3], 3));
            a[3] = (u8)(mul(b[0], 3) ^ b[1] ^ b[2] ^ mul(b[3], 2));
        } else {
            a[0] = (u8)(mul(b[0], 14) ^ mul(b[1], 11) ^ mul(b[2], 13) ^ mul(b[3], 9));
            a[1] = (u8)(mul(b[0], 9) ^ mul(b[1], 14) ^ mul(b[2], 11) ^ mul(b[3], 13));
            a[2] = (u8)(mul(b[0], 13) ^ mul(b[1], 9) ^ mul(b[2], 14) ^ mul(b[3], 11));
            a[3] = (u8)(mul(b[0], 11) ^ mul(b[1], 13) ^ mul(b[2], 9) ^ mul(b[3], 14));
        }
    }
}

void aes128EncryptBlock(const Aes128Context* ctx, void* dst, const void* src)
{
    u8 s[16]; memcpy(s, src, 16);
    addrk(s, ctx->rk);
    for (int r = 1; r < 10; r++) { sub(s, sbox); shift(s, 0); mix(s, 0); addrk(s, ctx->rk + 16 * r); }
    sub(s, sbox); shift(s, 0); addrk(s, ctx->rk + 160);
    memcpy(dst, s, 16);
}

void aes128DecryptBlock(const Aes128Context* ctx, void* dst, const void* src)
{
    u8 s[16]; memcpy(s, src, 16);
    addrk(s, ctx->rk + 160);
    for (int r = 9; r >= 1; r--) { shift(s, 1); sub(s, isbox); addrk(s, ctx->rk + 16 * r); mix(s, 1); }
    shift(s, 1); sub(s, isbox); addrk(s, ctx->rk);
    memcpy(dst, s, 16);
}
