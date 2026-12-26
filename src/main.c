// Playdate Muse Gadget — Phase 2 full.
// HTTPS refresh/fetch_vms -> WSS + Noise_XX_25519_AESGCM_SHA256 ->
// link.register -> chat subscribe/send. Pairing state lives in the app
// data folder (pairing.json / sdk_token), never in the pdx.
// Crypto: Monocypher (X25519, BSD-2/CC0), tiny-AES-c (AES-256, MIT/Unlicense),
// Brad Conte SHA-256 (public domain style). AES-GCM + Noise implemented here.
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "pd_api.h"
#include "monocypher.h"
#include "aes.h"
#include "sha256.h"

#define API_HOST "api.muse.ai"
#define LINE_LEN 128
#define RX_CAP (96 * 1024)
#define MSG_CAP (72 * 1024)
static PlaydateAPI* pd;
static LCDFont* font = NULL;
static LCDBitmap* avatar = NULL;
// ---- UI: chat bubbles + status (debug log stays off-screen) ----
#define MAX_MSGS 40
#define MSG_TEXT 768
#define MAX_WRAP 14
#define BUBBLE_TEXT_W 264
#define LINE_H 18
enum { ROLE_MUSE, ROLE_LEO, ROLE_SYS };
typedef struct {
	uint8_t role;
	char text[MSG_TEXT];
	int nlines;
	char lines[MAX_WRAP][LINE_LEN];
	int widths[MAX_WRAP];
	int height; // bubble height incl padding
} Msg;
static Msg msgs[MAX_MSGS];
static int nmsgs = 0;
static int scroll_px = 0, follow_bottom = 1;
static char status_text[64] = "起動中";
static unsigned int last_muse_ms = 0;

static const uint8_t ascii_adv[95] = {
	5,5,7,9,8,12,11,4,5,5,8,8,5,5,5,6,
	8,8,8,8,8,8,8,8,8,8,5,5,8,8,8,7,
	13,9,10,9,11,8,8,10,11,6,5,9,8,13,11,11,
	9,11,9,8,8,11,9,13,9,9,8,5,6,5,8,7,
	5,8,9,7,9,8,6,9,9,5,5,8,5,13,9,9,
	9,9,7,7,6,9,8,11,8,8,7,6,8,6,8,
};
static int char_w(unsigned char c, int clen)
{
	if (clen != 1) return 16;
	return (c >= 0x20 && c < 0x7f) ? ascii_adv[c - 0x20] : 8;
}
static void wrap_msg(Msg* m)
{
	m->nlines = 0;
	const char* s = m->text;
	char buf[LINE_LEN]; int i = 0, w = 0;
	while (*s && m->nlines < MAX_WRAP) {
		unsigned char c = (unsigned char)*s;
		if (c == '\n') {
			buf[i] = 0;
			strcpy(m->lines[m->nlines], buf); m->widths[m->nlines] = w; m->nlines++;
			i = 0; w = 0; s++; continue;
		}
		int clen = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : 4;
		int cw = char_w(c, clen);
		if ((w + cw > BUBBLE_TEXT_W || i + clen >= LINE_LEN - 1) && i > 0) {
			buf[i] = 0;
			strcpy(m->lines[m->nlines], buf); m->widths[m->nlines] = w; m->nlines++;
			i = 0; w = 0;
			if (c == ' ') { s++; continue; }
			if (m->nlines >= MAX_WRAP) break;
		}
		if (c < 32) { s += clen; continue; }
		memcpy(buf + i, s, clen); i += clen; w += cw; s += clen;
	}
	if (i && m->nlines < MAX_WRAP) {
		buf[i] = 0;
		strcpy(m->lines[m->nlines], buf); m->widths[m->nlines] = w; m->nlines++;
	}
	if (!m->nlines) { m->lines[0][0] = 0; m->widths[0] = 0; m->nlines = 1; }
	m->height = m->nlines * LINE_H + 12;
}
static int chat_total_h(void)
{
	int h = 0;
	for (int i = 0; i < nmsgs; i++) h += msgs[i].height + 7;
	return h;
}
#define CHAT_VIEW_H 172
static void scroll_to_bottom(void)
{
	int max = chat_total_h() - CHAT_VIEW_H;
	scroll_px = max > 0 ? max : 0;
}
static Msg* add_msg(int role, const char* text)
{
	if (nmsgs == MAX_MSGS) { memmove(msgs, msgs + 1, (MAX_MSGS - 1) * sizeof(Msg)); nmsgs--; }
	Msg* m = &msgs[nmsgs++];
	memset(m, 0, sizeof(Msg));
	m->role = role;
	strncpy(m->text, text, MSG_TEXT - 1);
	wrap_msg(m);
	if (follow_bottom) scroll_to_bottom();
	return m;
}
static void muse_say(const char* text) // streaming deltas append to last Muse bubble
{
	unsigned int now = pd->system->getCurrentTimeMilliseconds();
	if (nmsgs && msgs[nmsgs - 1].role == ROLE_MUSE && now - last_muse_ms < 4000 &&
		strlen(msgs[nmsgs - 1].text) + strlen(text) < MSG_TEXT - 1) {
		strcat(msgs[nmsgs - 1].text, text);
		wrap_msg(&msgs[nmsgs - 1]);
		if (follow_bottom) scroll_to_bottom();
	} else add_msg(ROLE_MUSE, text);
	last_muse_ms = now;
}
static void set_status(const char* s) { strncpy(status_text, s, sizeof(status_text) - 1); status_text[sizeof(status_text) - 1] = 0; }
static int contains(const char* s, const char* sub) { return strstr(s, sub) != NULL; }
// debug log: console + status line; errors also become a system bubble
static void logline(const char* buf)
{
	pd->system->logToConsole("%s", buf);
	if (contains(buf, "refreshing")) set_status("トークン更新中");
	else if (contains(buf, "fetch_vms")) set_status("接続先を確認中");
	else if (contains(buf, "ws upgrade")) set_status("接続中");
	else if (contains(buf, "noise")) set_status("暗号化接続中");
	else if (contains(buf, "registered OK")) set_status("オンライン");
	else if (contains(buf, "subscribed")) set_status("オンライン");
	else if (contains(buf, "recording")) set_status("録音中");
	else if (contains(buf, "sending voice")) set_status("音声送信中");
	else if (contains(buf, "voice sent")) set_status("オンライン");
	else if (contains(buf, "mic allowed")) set_status("オンライン");
	if (contains(buf, "fail") || contains(buf, "denied") || contains(buf, "timeout") ||
		contains(buf, "closed") || contains(buf, "no pairing") || contains(buf, "too short") ||
		contains(buf, "not connected") || contains(buf, "dropped") || contains(buf, "expired")) {
		add_msg(ROLE_SYS, buf);
		set_status("エラー");
	}
}
static void logwrap(const char* s) { pd->system->logToConsole("%s", s); } // debug only now
static void logint(const char* pre, int v, const char* suf)
{
	char buf[LINE_LEN]; int i = 0;
	while (*pre && i < LINE_LEN - 16) buf[i++] = *pre++;
	if (v < 0) { buf[i++] = '-'; v = -v; }
	char num[12]; int n = 0;
	if (!v) num[n++] = '0';
	while (v > 0) { num[n++] = '0' + v % 10; v /= 10; }
	while (n > 0) buf[i++] = num[--n];
	while (*suf && i < LINE_LEN - 1) buf[i++] = *suf++;
	buf[i] = 0; logline(buf);
}

// ---- RNG (seeded from clock; Playdate has no RNG API) ----
static uint32_t rng_s[4];
static uint32_t rng32(void)
{
	uint32_t t = rng_s[3], s = rng_s[0];
	rng_s[3] = rng_s[2]; rng_s[2] = rng_s[1]; rng_s[1] = s;
	t ^= t << 11; t ^= t >> 8;
	rng_s[0] = t ^ s ^ (s >> 19);
	return rng_s[0];
}
static void rand_bytes(uint8_t* p, int n) { while (n > 0) { uint32_t r = rng32(); for (int i = 0; i < 4 && n > 0; i++, n--) *p++ = r >> (8 * i); } }
static void seed_rng(void)
{
	unsigned int ms = 0; unsigned int epoch = pd->system->getSecondsSinceEpoch(&ms);
	uint32_t x = epoch ^ (ms << 16) ^ pd->system->getCurrentTimeMilliseconds() ^ (uint32_t)(uintptr_t)&rng_s;
	for (int i = 0; i < 4; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; rng_s[i] = x ? x : 0x9e3779b9u + i; }
	for (int i = 0; i < 16; i++) rng32();
}

// ---- SHA-256 / HMAC / HKDF (Noise flavour) ----
static void sha256(const uint8_t* d, size_t n, uint8_t out[32])
{ SHA256_CTX c; sha256_init(&c); sha256_update(&c, d, n); sha256_final(&c, out); }
static void sha256_2(const uint8_t* a, size_t an, const uint8_t* b, size_t bn, uint8_t out[32])
{ SHA256_CTX c; sha256_init(&c); sha256_update(&c, a, an); sha256_update(&c, b, bn); sha256_final(&c, out); }
static void hmac256(const uint8_t* key, size_t kn, const uint8_t* d1, size_t n1,
	const uint8_t* d2, size_t n2, uint8_t out[32])
{
	uint8_t k[64], pad[64], inner[32];
	memset(k, 0, 64);
	if (kn > 64) sha256(key, kn, k); else memcpy(k, key, kn);
	for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
	SHA256_CTX c; sha256_init(&c); sha256_update(&c, pad, 64);
	if (n1) sha256_update(&c, d1, n1);
	if (n2) sha256_update(&c, d2, n2);
	sha256_final(&c, inner);
	for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
	sha256_init(&c); sha256_update(&c, pad, 64); sha256_update(&c, inner, 32);
	sha256_final(&c, out);
}
// HKDF(salt=ck, ikm, info="") -> out1,out2[,out3]
static void noise_hkdf(const uint8_t ck[32], const uint8_t* ikm, size_t ikm_len,
	uint8_t o1[32], uint8_t o2[32], uint8_t o3[32])
{
	uint8_t temp[32], one = 1, two = 2, three = 3;
	hmac256(ck, 32, ikm, ikm_len, NULL, 0, temp);
	hmac256(temp, 32, &one, 1, NULL, 0, o1);
	hmac256(temp, 32, o1, 32, &two, 1, o2);
	if (o3) hmac256(temp, 32, o2, 32, &three, 1, o3);
}

// ---- AES-256-GCM ----
static void gf128_mul(uint8_t x[16], const uint8_t y[16])
{
	uint8_t z[16] = {0}, v[16]; memcpy(v, y, 16);
	for (int i = 0; i < 16; i++) for (int j = 7; j >= 0; j--) {
		if ((x[i] >> j) & 1) for (int k = 0; k < 16; k++) z[k] ^= v[k];
		int lsb = v[15] & 1;
		for (int k = 15; k > 0; k--) v[k] = (v[k] >> 1) | (v[k - 1] << 7);
		v[0] >>= 1;
		if (lsb) v[0] ^= 0xe1;
	}
	memcpy(x, z, 16);
}
static void ghash(const uint8_t H[16], const uint8_t* ad, size_t adn,
	const uint8_t* ct, size_t ctn, uint8_t out[16])
{
	uint8_t y[16] = {0}, blk[16];
	const uint8_t* parts[2] = {ad, ct}; size_t lens[2] = {adn, ctn};
	for (int p = 0; p < 2; p++) {
		size_t off = 0;
		while (off < lens[p]) {
			memset(blk, 0, 16);
			size_t take = lens[p] - off > 16 ? 16 : lens[p] - off;
			memcpy(blk, parts[p] + off, take);
			for (int k = 0; k < 16; k++) y[k] ^= blk[k];
			gf128_mul(y, H);
			off += take;
		}
	}
	memset(blk, 0, 16);
	uint64_t ab = (uint64_t)adn * 8, cb = (uint64_t)ctn * 8;
	for (int i = 0; i < 8; i++) { blk[7 - i] = ab >> (8 * i); blk[15 - i] = cb >> (8 * i); }
	for (int k = 0; k < 16; k++) y[k] ^= blk[k];
	gf128_mul(y, H);
	memcpy(out, y, 16);
}
// encrypt in place, append 16B tag at buf+len. nonce = 64-bit counter.
static void aes_gcm_enc(const uint8_t key[32], uint64_t nonce,
	const uint8_t* ad, size_t adn, uint8_t* buf, size_t len)
{
	struct AES_ctx ctx; AES_init_ctx(&ctx, key);
	uint8_t H[16] = {0}; AES_ECB_encrypt(&ctx, H);
	uint8_t J0[16] = {0}, ctr[16], ks[16];
	for (int i = 0; i < 8; i++) J0[11 - i] = nonce >> (8 * i);
	J0[15] = 1; memcpy(ctr, J0, 16);
	for (size_t off = 0; off < len; off += 16) {
		uint32_t c = ((uint32_t)ctr[12] << 24) | (ctr[13] << 16) | (ctr[14] << 8) | ctr[15];
		c++;
		ctr[12] = c >> 24; ctr[13] = c >> 16; ctr[14] = c >> 8; ctr[15] = c;
		memcpy(ks, ctr, 16); AES_ECB_encrypt(&ctx, ks);
		size_t take = len - off > 16 ? 16 : len - off;
		for (size_t i = 0; i < take; i++) buf[off + i] ^= ks[i];
	}
	uint8_t s[16]; ghash(H, ad, adn, buf, len, s);
	memcpy(ks, J0, 16); AES_ECB_encrypt(&ctx, ks);
	for (int i = 0; i < 16; i++) buf[len + i] = s[i] ^ ks[i];
}
static int aes_gcm_dec(const uint8_t key[32], uint64_t nonce,
	const uint8_t* ad, size_t adn, uint8_t* buf, size_t len) // len includes tag
{
	if (len < 16) return 0;
	size_t plen = len - 16;
	struct AES_ctx ctx; AES_init_ctx(&ctx, key);
	uint8_t H[16] = {0}; AES_ECB_encrypt(&ctx, H);
	uint8_t J0[16] = {0};
	for (int i = 0; i < 8; i++) J0[11 - i] = nonce >> (8 * i);
	J0[15] = 1;
	uint8_t s[16]; ghash(H, ad, adn, buf, plen, s);
	uint8_t ks[16]; memcpy(ks, J0, 16); AES_ECB_encrypt(&ctx, ks);
	uint8_t diff = 0;
	for (int i = 0; i < 16; i++) diff |= (s[i] ^ ks[i]) ^ buf[plen + i];
	if (diff) return 0;
	uint8_t ctr[16]; memcpy(ctr, J0, 16);
	for (size_t off = 0; off < plen; off += 16) {
		uint32_t c = ((uint32_t)ctr[12] << 24) | (ctr[13] << 16) | (ctr[14] << 8) | ctr[15];
		c++;
		ctr[12] = c >> 24; ctr[13] = c >> 16; ctr[14] = c >> 8; ctr[15] = c;
		memcpy(ks, ctr, 16); AES_ECB_encrypt(&ctx, ks);
		size_t take = plen - off > 16 ? 16 : plen - off;
		for (size_t i = 0; i < take; i++) buf[off + i] ^= ks[i];
	}
	return 1;
}

// ---- Noise XX initiator ----
static uint8_t nz_h[32], nz_ck[32], nz_k[32]; static int nz_has_k; static uint64_t nz_nonce;
static uint8_t nz_e_sk[32], nz_e_pk[32], nz_s_sk[32], nz_s_pk[32], nz_re[32];
static uint8_t send_key[32], recv_key[32]; static uint64_t send_nonce, recv_nonce;
static void mix_hash(const uint8_t* d, size_t n) { sha256_2(nz_h, 32, d, n, nz_h); }
static void mix_key(const uint8_t* ikm, size_t n)
{
	uint8_t o2[32]; noise_hkdf(nz_ck, ikm, n, nz_ck, o2, NULL);
	memcpy(nz_k, o2, 32); nz_has_k = 1; nz_nonce = 0;
}
static size_t enc_and_hash(uint8_t* buf, size_t len) // in place, returns len+16
{
	if (nz_has_k) { aes_gcm_enc(nz_k, nz_nonce++, nz_h, 32, buf, len); len += 16; }
	mix_hash(buf, len);
	return len;
}
static void noise_init(void)
{
	const char* name = "Noise_XX_25519_AESGCM_SHA256";
	memset(nz_h, 0, 32); memcpy(nz_h, name, strlen(name));
	memcpy(nz_ck, nz_h, 32); nz_has_k = 0; nz_nonce = 0;
	mix_hash((const uint8_t*)"", 0); // empty prologue
	rand_bytes(nz_e_sk, 32); crypto_x25519_public_key(nz_e_pk, nz_e_sk);
	rand_bytes(nz_s_sk, 32); crypto_x25519_public_key(nz_s_pk, nz_s_sk);
}

// ---- pairing state (data folder) ----
static char node_id[64], access_token[1200], refresh_token[512], sdk_token[128];
static char noise_host[128], preferred_vm[64], vm_id[64], vm_auth[1200];
static long saved_at = 0;
static char filebuf[8192];

static int read_data_file(const char* name, char* out, int cap)
{
	SDFile* f = pd->file->open(name, kFileReadData);
	if (!f) return 0;
	int n = pd->file->read(f, out, cap - 1);
	pd->file->close(f);
	if (n < 0) n = 0;
	out[n] = 0;
	return n;
}
// extract "key":"value" string (basic unescape), search from `from`
static int json_str(const char* from, const char* key, char* out, int cap)
{
	char pat[80]; int i = 0;
	pat[i++] = '"';
	while (*key && i < 70) pat[i++] = *key++;
	pat[i++] = '"'; pat[i] = 0;
	const char* p = strstr(from, pat);
	if (!p) return 0;
	p += i;
	while (*p == ' ' || *p == ':' || *p == '\t') p++;
	if (*p != '"') return 0;
	p++;
	int o = 0;
	while (*p && *p != '"' && o < cap - 5) {
		if (*p == '\\' && p[1] == 'u') {
			unsigned int cp = 0;
			for (int k = 0; k < 4; k++) {
				char h = p[2 + k]; cp <<= 4;
				cp |= h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 :
					h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0;
			}
			p += 6;
			if (cp >= 0xd800 && cp < 0xdc00 && p[0] == '\\' && p[1] == 'u') {
				unsigned int lo = 0;
				for (int k = 0; k < 4; k++) {
					char h = p[2 + k]; lo <<= 4;
					lo |= h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 :
						h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0;
				}
				if (lo >= 0xdc00 && lo < 0xe000) { cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00); p += 6; }
			}
			if (cp < 0x80) out[o++] = cp;
			else if (cp < 0x800) { out[o++] = 0xc0 | (cp >> 6); out[o++] = 0x80 | (cp & 63); }
			else if (cp < 0x10000) { out[o++] = 0xe0 | (cp >> 12); out[o++] = 0x80 | ((cp >> 6) & 63); out[o++] = 0x80 | (cp & 63); }
			else { out[o++] = 0xf0 | (cp >> 18); out[o++] = 0x80 | ((cp >> 12) & 63); out[o++] = 0x80 | ((cp >> 6) & 63); out[o++] = 0x80 | (cp & 63); }
		}
		else if (*p == '\\' && p[1]) { p++; out[o++] = (*p == 'n') ? '\n' : *p; p++; }
		else out[o++] = *p++;
	}
	out[o] = 0;
	return 1;
}
static long json_long(const char* from, const char* key)
{
	char pat[80]; int i = 0; pat[i++] = '"';
	while (*key && i < 70) pat[i++] = *key++;
	pat[i++] = '"'; pat[i] = 0;
	const char* p = strstr(from, pat);
	if (!p) return 0;
	p += i;
	while (*p && (*p < '0' || *p > '9') && *p != '-') p++;
	return strtol(p, NULL, 10);
}
static int load_state(void)
{
	if (!read_data_file("pairing.json", filebuf, sizeof(filebuf))) { logline("no pairing.json in data"); return 0; }
	json_str(filebuf, "node_id", node_id, sizeof(node_id));
	json_str(filebuf, "access_token", access_token, sizeof(access_token));
	json_str(filebuf, "refresh_token", refresh_token, sizeof(refresh_token));
	json_str(filebuf, "noise_host", noise_host, sizeof(noise_host));
	json_str(filebuf, "preferred_vm_id", preferred_vm, sizeof(preferred_vm));
	saved_at = json_long(filebuf, "access_token_saved_at");
	if (!noise_host[0]) strcpy(noise_host, "hatch.metaaivm.com");
	read_data_file("sdk_token", sdk_token, sizeof(sdk_token));
	char* nl = strchr(sdk_token, '\n'); if (nl) *nl = 0;
	logwrap(node_id);
	return node_id[0] && refresh_token[0];
}
static void save_state(void)
{
	// reconstruct pairing.json with known fields (device owns state now)
	static char out[4096]; int o = 0;
	#define APP(s) do { int l = strlen(s); memcpy(out + o, s, l); o += l; } while (0)
	APP("{\"access_token\":\""); APP(access_token);
	APP("\",\"refresh_token\":\""); APP(refresh_token);
	APP("\",\"token_type\":\"device\",\"api_url_v2\":\"https://" API_HOST "\"");
	APP(",\"noise_host\":\""); APP(noise_host);
	APP("\",\"node_id\":\""); APP(node_id);
	APP("\",\"preferred_vm_id\":\""); APP(preferred_vm);
	APP("\",\"access_token_saved_at\":");
	char num[24]; long v = saved_at; int ni = 0;
	if (!v) num[ni++] = '0';
	char rev[24]; int ri = 0;
	while (v > 0) { rev[ri++] = '0' + v % 10; v /= 10; }
	while (ri > 0) num[ni++] = rev[--ri];
	num[ni] = 0; APP(num); APP("}");
	#undef APP
	SDFile* f = pd->file->open("pairing.json", kFileWrite);
	if (f) { pd->file->write(f, out, o); pd->file->close(f); logline("state written back"); }
}

// ---- generic TCP request/response + WS ----
enum { ST_IDLE, ST_HTTP, ST_WS_UPGRADE, ST_NOISE2, ST_LIVE, ST_DONE } state = ST_IDLE;
static TCPConnection* conn = NULL;
static uint8_t rxbuf[RX_CAP]; static int rxlen = 0;
static char reqbuf[4096]; static int reqlen = 0;
static int http_step = 0; // 0 refresh, 1 fetch_vms
static unsigned int last_ping = 0, conn_deadline = 0;

static void start_http(int step);
static void http_closed_hook(TCPConnection* c, PDNetErr err);
static void start_ws(void);

static void on_live(void);
static void handle_ws_msg(uint8_t* data, int len);
static void ws_send(const uint8_t* data, int len, int opcode);

static void conn_closed_cb(TCPConnection* c, PDNetErr err)
{
	(void)c;
	if (state == ST_LIVE || state == ST_NOISE2 || state == ST_WS_UPGRADE)
		logint("ws closed err=", (int)err, " A:reconnect");
	state = ST_DONE;
}
static void open_cb(TCPConnection* c, PDNetErr err, void* ud)
{
	(void)ud;
	if (err != NET_OK) { logint("open failed err=", (int)err, ""); state = ST_DONE; return; }
	int off = 0;
	while (off < reqlen) {
		int w = pd->network->tcp->write(c, reqbuf + off, reqlen - off);
		if (w <= 0) { logint("write err=", w, ""); state = ST_DONE; return; }
		off += w;
	}
}
static void connect_to(const char* host, const char* purpose)
{
	rxlen = 0;
	conn_deadline = pd->system->getCurrentTimeMilliseconds() + 30000;
	// requestAccess is per host; call each time (cached after first allow)
	extern void access_cb(bool, void*);
	enum accessReply r = pd->network->tcp->requestAccess(host, 443, true, purpose, access_cb, (void*)host);
	if (r == kAccessDeny) { logline("access denied"); state = ST_DONE; }
	else if (r == kAccessAllow) access_cb(true, (void*)host);
}
void access_cb(bool allowed, void* ud)
{
	if (!allowed) { logline("access not allowed"); state = ST_DONE; return; }
	conn = pd->network->tcp->newConnection((const char*)ud, 443, true);
	pd->network->tcp->setConnectionClosedCallback(conn, http_closed_hook);
	pd->network->tcp->setReadBufferSize(conn, RX_CAP);
	PDNetErr err = pd->network->tcp->open(conn, open_cb, NULL);
	if (err != NET_OK) logint("tcp open err=", (int)err, "");
}

// build reqbuf without printf
static int rb_len;
static void rb_reset(void) { rb_len = 0; reqbuf[0] = 0; }
static void rb_add(const char* s) { int l = strlen(s); memcpy(reqbuf + rb_len, s, l); rb_len += l; reqbuf[rb_len] = 0; }
static void rb_addn(const char* s, int n) { memcpy(reqbuf + rb_len, s, n); rb_len += n; reqbuf[rb_len] = 0; }
static void rb_int(int v)
{
	char num[16], rev[16]; int ri = 0, ni = 0;
	if (!v) num[ni++] = '0';
	while (v > 0) { rev[ri++] = '0' + v % 10; v /= 10; }
	while (ri > 0) num[ni++] = rev[--ri];
	num[ni] = 0; rb_add(num);
}

static void start_http(int step)
{
	http_step = step; state = ST_HTTP;
	rb_reset();
	if (step == 0) { // refresh
		static char body[1024]; int bl = 0;
		#define BAPP(s) do { int l = strlen(s); memcpy(body + bl, s, l); bl += l; } while (0)
		BAPP("{\"device_id\":\""); BAPP(node_id); BAPP("\"");
		if (sdk_token[0]) { BAPP(",\"sdk_token\":\""); BAPP(sdk_token); BAPP("\""); }
		BAPP("}"); body[bl] = 0;
		#undef BAPP
		rb_add("POST /device_token/refresh HTTP/1.1\r\nHost: " API_HOST
			"\r\nAuthorization: Bearer ");
		if (strncmp(refresh_token, "hatch_refresh:", 14) != 0) rb_add("hatch_refresh:");
		rb_add(refresh_token);
		rb_add("\r\nContent-Type: application/json\r\nContent-Length: ");
		rb_int(bl);
		rb_add("\r\nConnection: close\r\n\r\n");
		rb_addn(body, bl);
		logline("refreshing token...");
	} else {
		rb_add("GET /fetch_vms HTTP/1.1\r\nHost: " API_HOST
			"\r\nAuthorization: Bearer ");
		rb_add(access_token);
		rb_add("\r\nX-API-Version: 1.0.0\r\nConnection: close\r\n\r\n");
		logline("fetch_vms...");
	}
	reqlen = rb_len;
	connect_to(API_HOST, "Muse Gadget API");
}

// returns body pointer in rxbuf (NUL-terminated), status via out; chunked decoded in place
static char* http_body(int* status)
{
	rxbuf[rxlen < RX_CAP ? rxlen : RX_CAP - 1] = 0;
	*status = 0;
	char* sp = strchr((char*)rxbuf, ' ');
	if (sp) *status = atoi(sp + 1);
	char* body = strstr((char*)rxbuf, "\r\n\r\n");
	if (!body) return (char*)rxbuf;
	body += 4;
	if (strstr((char*)rxbuf, "chunked") && body - (char*)rxbuf < 2048) {
		char* rd = body, *wr = body;
		while (1) {
			long sz = strtol(rd, NULL, 16);
			char* eol = strstr(rd, "\r\n");
			if (!eol || sz <= 0) break;
			rd = eol + 2;
			memmove(wr, rd, sz); wr += sz; rd += sz + 2;
		}
		*wr = 0;
	}
	return body;
}
static void http_done(void)
{
	int status; char* body = http_body(&status);
	logint("http status=", status, "");
	if (http_step == 0) {
		char at[1200], rt[512];
		if (status == 200 && json_str(body, "access_token", at, sizeof(at)) &&
			json_str(body, "refresh_token", rt, sizeof(rt))) {
			strcpy(access_token, at); strcpy(refresh_token, rt);
			saved_at = (long)pd->system->getSecondsSinceEpoch(NULL);
			save_state();
			start_http(1);
		} else { logline("refresh failed"); state = ST_DONE; }
		return;
	}
	if (status == 401) { logline("token expired, refresh"); start_http(0); return; }
	if (status != 200) { logline("fetch_vms failed"); state = ST_DONE; return; }
	// find preferred vm, else first
	const char* anchor = preferred_vm[0] ? strstr(body, preferred_vm) : NULL;
	if (!anchor) anchor = body;
	if (!json_str(anchor, "vm_auth_token", vm_auth, sizeof(vm_auth))) {
		// auth token may precede vm_id in the object: search whole body
		if (!json_str(body, "vm_auth_token", vm_auth, sizeof(vm_auth))) {
			logline("no vm_auth_token"); state = ST_DONE; return;
		}
	}
	if (preferred_vm[0] && strstr(body, preferred_vm)) strcpy(vm_id, preferred_vm);
	else json_str(body, "vm_id", vm_id, sizeof(vm_id));
	logwrap(vm_id);
	start_ws();
}

// ---- WebSocket ----
static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void base64_16(const uint8_t in[16], char out[25])
{
	int o = 0;
	for (int i = 0; i < 15; i += 3) {
		uint32_t v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
		out[o++] = b64[v >> 18]; out[o++] = b64[(v >> 12) & 63];
		out[o++] = b64[(v >> 6) & 63]; out[o++] = b64[v & 63];
	}
	uint32_t v = in[15] << 16;
	out[o++] = b64[v >> 18]; out[o++] = b64[(v >> 12) & 63];
	out[o++] = '='; out[o++] = '='; out[o] = 0;
}
static void start_ws(void)
{
	state = ST_WS_UPGRADE;
	uint8_t key[16]; rand_bytes(key, 16);
	char keyb64[25]; base64_16(key, keyb64);
	rb_reset();
	rb_add("GET /v1/noise?vm_id="); rb_add(vm_id);
	rb_add(" HTTP/1.1\r\nHost: "); rb_add(noise_host);
	rb_add("\r\nAuthorization: Bearer "); rb_add(vm_auth);
	rb_add("\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ");
	rb_add(keyb64);
	rb_add("\r\nSec-WebSocket-Version: 13\r\n\r\n");
	reqlen = rb_len;
	logline("ws upgrade...");
	connect_to(noise_host, "Muse Gadget connection");
}
static uint8_t ws_tx[MSG_CAP + 64];
static void ws_send(const uint8_t* data, int len, int opcode)
{
	int o = 0;
	ws_tx[o++] = 0x80 | opcode;
	if (len < 126) ws_tx[o++] = 0x80 | len;
	else if (len < 65536) { ws_tx[o++] = 0x80 | 126; ws_tx[o++] = len >> 8; ws_tx[o++] = len; }
	else { ws_tx[o++] = 0x80 | 127; for (int i = 7; i >= 0; i--) ws_tx[o++] = (uint64_t)len >> (8 * i); }
	uint8_t mask[4]; rand_bytes(mask, 4);
	memcpy(ws_tx + o, mask, 4); o += 4;
	for (int i = 0; i < len; i++) ws_tx[o + i] = data[i] ^ mask[i & 3];
	o += len;
	int off = 0;
	while (off < o) {
		int w = pd->network->tcp->write(conn, ws_tx + off, o - off);
		if (w <= 0) { logint("ws write err=", w, ""); return; }
		off += w;
	}
}
// parse complete frames from rxbuf; returns bytes consumed
static uint8_t msgbuf[MSG_CAP]; static int msglen = 0;
static int ws_parse(void)
{
	int off = 0;
	while (rxlen - off >= 2) {
		uint8_t b0 = rxbuf[off], b1 = rxbuf[off + 1];
		int fin = b0 & 0x80, opcode = b0 & 0x0f;
		uint64_t plen = b1 & 0x7f;
		int hdr = 2;
		if (plen == 126) { if (rxlen - off < 4) break; plen = (rxbuf[off + 2] << 8) | rxbuf[off + 3]; hdr = 4; }
		else if (plen == 127) {
			if (rxlen - off < 10) break;
			plen = 0; for (int i = 0; i < 8; i++) plen = (plen << 8) | rxbuf[off + 2 + i];
			hdr = 10;
		}
		int masked = b1 & 0x80;
		if (masked) hdr += 4;
		if (plen > MSG_CAP) { logline("ws frame too big"); state = ST_DONE; return rxlen; }
		if (rxlen - off < hdr + (int)plen) break;
		uint8_t* payload = rxbuf + off + hdr;
		if (masked) { uint8_t* m = rxbuf + off + hdr - 4; for (uint64_t i = 0; i < plen; i++) payload[i] ^= m[i & 3]; }
		if (opcode == 9) ws_send(payload, plen, 10); // ping -> pong
		else if (opcode == 8) { logline("ws close frame"); state = ST_DONE; }
		else if (opcode == 2 || opcode == 1 || opcode == 0) {
			if (msglen + (int)plen <= MSG_CAP) { memcpy(msgbuf + msglen, payload, plen); msglen += plen; }
			if (fin) { handle_ws_msg(msgbuf, msglen); msglen = 0; }
		}
		off += hdr + plen;
	}
	return off;
}

// ---- protobuf-ish envelope ----
static uint8_t plain[MSG_CAP];
static int pb_varint(uint8_t* out, uint64_t v)
{ int n = 0; while (v >= 0x80) { out[n++] = (v & 0x7f) | 0x80; v >>= 7; } out[n++] = v; return n; }
static int pb_field_varint(uint8_t* out, int field, uint64_t v)
{ int n = pb_varint(out, (field << 3) | 0); return n + pb_varint(out + n, v); }
static int pb_field_bytes(uint8_t* out, int field, const uint8_t* d, int len)
{
	int n = pb_varint(out, (field << 3) | 2);
	n += pb_varint(out + n, len);
	memcpy(out + n, d, len);
	return n + len;
}
// read one field; returns next offset or -1. value/len for delimited, var for varint
static int pb_read(const uint8_t* d, int len, int off, int* field, int* wire,
	uint64_t* var, const uint8_t** val, int* vlen)
{
	if (off >= len) return -1;
	uint64_t key = 0; int shift = 0;
	while (off < len) { uint8_t b = d[off++]; key |= (uint64_t)(b & 0x7f) << shift; shift += 7; if (!(b & 0x80)) break; }
	*field = key >> 3; *wire = key & 7; *var = 0; *val = NULL; *vlen = 0;
	if (*wire == 0) {
		shift = 0;
		while (off < len) { uint8_t b = d[off++]; *var |= (uint64_t)(b & 0x7f) << shift; shift += 7; if (!(b & 0x80)) break; }
	} else if (*wire == 2) {
		uint64_t l = 0; shift = 0;
		while (off < len) { uint8_t b = d[off++]; l |= (uint64_t)(b & 0x7f) << shift; shift += 7; if (!(b & 0x80)) break; }
		if (off + (int)l > len) return -1;
		*val = d + off; *vlen = l; off += l;
	} else if (*wire == 5) off += 4;
	else if (*wire == 1) off += 8;
	else return -1;
	return off <= len ? off : -1;
}

// encrypt + send one ServiceRequest(service, ServiceFrame)
static int next_stream = 1;
static void send_envelope(int service, const uint8_t* frame, int flen)
{
	static uint8_t req[MSG_CAP], wrapped[MSG_CAP];
	int rn = 0;
	if (service) rn += pb_field_varint(req + rn, 1, service);
	rn += pb_field_bytes(req + rn, 2, frame, flen);
	int wn = 0;
	wn += pb_field_varint(wrapped + wn, 1, (uint64_t)(int64_t)(rng32() | ((uint64_t)rng32() << 32)));
	wn += pb_field_varint(wrapped + wn, 3, 1); // total_chunks
	wn += pb_field_bytes(wrapped + wn, 4, req, rn);
	aes_gcm_enc(send_key, send_nonce++, NULL, 0, wrapped, wn);
	ws_send(wrapped, wn + 16, 2);
}
static void send_request(int stream, int service, const char* verb, const char* path,
	const char* headers[][2], int nheaders, const uint8_t* body, int blen, int end_body)
{
	static uint8_t app[8192], frame[MSG_CAP];
	int an = 0;
	an += pb_field_bytes(app + an, 1, (const uint8_t*)verb, strlen(verb));
	an += pb_field_bytes(app + an, 2, (const uint8_t*)path, strlen(path));
	for (int i = 0; i < nheaders; i++) {
		uint8_t hdr[512]; int hn = 0;
		hn += pb_field_bytes(hdr + hn, 1, (const uint8_t*)headers[i][0], strlen(headers[i][0]));
		hn += pb_field_bytes(hdr + hn, 2, (const uint8_t*)headers[i][1], strlen(headers[i][1]));
		an += pb_field_bytes(app + an, 3, hdr, hn);
	}
	if (blen) an += pb_field_bytes(app + an, 4, body, blen);
	if (end_body) an += pb_field_varint(app + an, 5, 1);
	int fn = 0;
	fn += pb_field_varint(frame + fn, 1, stream);
	fn += pb_field_bytes(frame + fn, 2, app, an);
	send_envelope(service, frame, fn);
}
static void send_body_chunk(int stream, int service, const uint8_t* data, int len, int end_body)
{
	static uint8_t chunk[MSG_CAP], frame[MSG_CAP];
	int cn = 0;
	if (len) cn += pb_field_bytes(chunk + cn, 1, data, len);
	if (end_body) cn += pb_field_varint(chunk + cn, 2, 1);
	int fn = 0;
	fn += pb_field_varint(frame + fn, 1, stream);
	fn += pb_field_bytes(frame + fn, 4, chunk, cn);
	send_envelope(service, frame, fn);
}

// ---- Noise handshake over WS ----
static void noise_send_msg1(void)
{
	noise_init();
	mix_hash(nz_e_pk, 32);
	mix_hash((const uint8_t*)"", 0); // encrypt_and_hash("") pre-key
	ws_send(nz_e_pk, 32, 2);
	state = ST_NOISE2;
	logline("noise msg1 sent");
}
static int noise_read_msg2(uint8_t* msg, int len)
{
	if (len < 32 + 48 + 16) { logline("msg2 short"); return 0; }
	memcpy(nz_re, msg, 32); mix_hash(nz_re, 32);
	uint8_t dh[32]; crypto_x25519(dh, nz_e_sk, nz_re); mix_key(dh, 32);
	uint8_t rs_ct[48]; memcpy(rs_ct, msg + 32, 48);
	uint8_t rs[48]; memcpy(rs, rs_ct, 48);
	if (!aes_gcm_dec(nz_k, nz_nonce, nz_h, 32, rs, 48)) { logline("msg2 rs decrypt fail"); return 0; }
	nz_nonce++; mix_hash(rs_ct, 48);
	crypto_x25519(dh, nz_e_sk, rs); mix_key(dh, 32);
	int plen = len - 80;
	uint8_t* payload = msg + 80;
	uint8_t payload_ct[256];
	if (plen > 256) { logline("msg2 payload big"); return 0; }
	memcpy(payload_ct, payload, plen);
	if (!aes_gcm_dec(nz_k, nz_nonce, nz_h, 32, payload, plen)) { logline("msg2 payload decrypt fail"); return 0; }
	nz_nonce++; mix_hash(payload_ct, plen);
	// msg3
	uint8_t m3[64]; memcpy(m3, nz_s_pk, 32);
	int n = enc_and_hash(m3, 32);
	crypto_x25519(dh, nz_s_sk, nz_re); mix_key(dh, 32);
	n += enc_and_hash(m3 + n, 0);
	ws_send(m3, n, 2);
	noise_hkdf(nz_ck, NULL, 0, send_key, recv_key, NULL);
	send_nonce = recv_nonce = 0;
	logline("noise established");
	return 1;
}

// ---- streams / chat ----
#define SESSION_ID "70ba4900-0000-4000-8000-000000000001"
static int control_stream = 0, subscribe_stream = 0, registered = 0, subscribed = 0, sent_once = 0;
static uint8_t ctrl_buf[16384]; static int ctrl_len = 0;
static char line_buf[8192]; static int line_len = 0;

static void send_register(void)
{
	static char msg[1024]; int o = 0;
	#define MAPP(s) do { int l = strlen(s); memcpy(msg + o, s, l); o += l; } while (0)
	uint8_t u[16]; rand_bytes(u, 16);
	char uuid[37]; const char* hx = "0123456789abcdef"; int ui = 0;
	for (int i = 0; i < 16; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10) uuid[ui++] = '-';
		uuid[ui++] = hx[u[i] >> 4]; uuid[ui++] = hx[u[i] & 15];
	}
	uuid[ui] = 0;
	MAPP("{\"type\":\"req\",\"id\":\""); MAPP(uuid);
	MAPP("\",\"method\":\"link.register\",\"params\":{\"node_id\":\""); MAPP(node_id);
	MAPP("\",\"display_name\":\"Playdate Muse Gadget\",\"platform\":\"playdate\","
		"\"version\":\"0.4.0\",\"device_family\":\"gadget\",\"model_id\":\"playdate\","
		"\"metadata\":{\"model_name\":\"Playdate\"},\"is_wakeup_supported\":false,"
		"\"commands_v2\":{}}}");
	#undef MAPP
	static uint8_t framed[1088];
	framed[0] = o; framed[1] = o >> 8; framed[2] = o >> 16; framed[3] = o >> 24;
	memcpy(framed + 4, msg, o);
	send_body_chunk(control_stream, 6, framed, o + 4, 0);
	logline("link.register sent");
}
static void send_subscribe(void)
{
	subscribe_stream = next_stream++;
	const char* hdrs[][2] = {{"Content-Type", "application/json"}, {"Accept", "application/x-ndjson"},
		{"x-app-id", "musegadget"}};
	char body[128]; int o = 0;
	const char* pre = "{\"session_id\":\"" SESSION_ID "\"}";
	memcpy(body, pre, strlen(pre)); o = strlen(pre);
	send_request(subscribe_stream, 0, "POST", "/chat/subscribe", hdrs, 3, (uint8_t*)body, o, 1);
	logline("subscribe sent");
}
static void send_chat(const char* text)
{
	int stream = next_stream++;
	const char* hdrs[][2] = {{"Content-Type", "application/json"}, {"x-app-id", "musegadget"}};
	static char body[512]; int o = 0;
	#define BAPP(s) do { int l = strlen(s); memcpy(body + o, s, l); o += l; } while (0)
	BAPP("{\"message\":\""); BAPP(text);
	BAPP("\",\"output_modality\":\"text\",\"device_id\":\""); BAPP(node_id);
	BAPP("\",\"session_id\":\"" SESSION_ID "\"}");
	#undef BAPP
	send_request(stream, 0, "POST", "/chat/stream", hdrs, 2, (uint8_t*)body, o, 1);
	add_msg(ROLE_LEO, text);
	sent_once = 1;
}
// ---- microphone voice note (hold B) ----
// Playdate mic callback: mono int16 @44100. Downsample x2 -> 22050 WAV,
// send as send_voice items[] file (audio/wav, base64), chunked upload.
#define REC_RATE 44100
#define REC_MAX_SEC 20
static int16_t rec_buf[REC_RATE * REC_MAX_SEC];
static volatile int rec_len = 0, recording = 0, rec_peak = 0;
static int mic_allowed = -1; // -1 unknown, 0 denied, 1 allowed

static int mic_cb(void* ctx, int16_t* buffer, int length)
{
	(void)ctx;
	if (!recording) return 0;
	int space = REC_RATE * REC_MAX_SEC - rec_len;
	if (length > space) length = space;
	for (int i = 0; i < length; i++) { int a = buffer[i] < 0 ? -buffer[i] : buffer[i]; if (a > rec_peak) rec_peak = a; }
	if (length > 0) { memcpy(rec_buf + rec_len, buffer, length * 2); rec_len += length; }
	return rec_len < REC_RATE * REC_MAX_SEC ? 1 : 0;
}
static void mic_access_cb(bool allowed, void* ud)
{
	(void)ud;
	mic_allowed = allowed ? 1 : 0;
	logline(allowed ? "mic allowed, hold B" : "mic denied");
}
static void rec_start(void)
{
	if (state != ST_LIVE) { logline("not connected"); return; }
	if (mic_allowed != 1) {
		enum accessReply r = pd->sound->requestMicAccess(
			"Send voice notes to Muse", mic_access_cb, NULL);
		if (r == kAccessAllow) mic_allowed = 1;
		else if (r == kAccessDeny) { mic_allowed = 0; logline("mic denied"); return; }
		else return; // dialog showing; callback will log
	}
	rec_len = 0; rec_peak = 0; recording = 1;
	int src = pd->sound->setMicCallback(mic_cb, NULL, kMicInputAutodetect);
	if (!src) { recording = 0; logline("mic start failed"); return; }
	logint("recording src=", src, " release B to send");
}
// streaming JSON body chunker for voice upload
static int voice_stream;
static uint8_t vchunk[12288]; static int vchunk_len;
static void vflush(int end)
{
	if (vchunk_len || end) send_body_chunk(voice_stream, 0, vchunk, vchunk_len, end);
	vchunk_len = 0;
}
static void vput(const uint8_t* d, int n)
{
	while (n > 0) {
		int take = (int)sizeof(vchunk) - vchunk_len;
		if (take > n) take = n;
		memcpy(vchunk + vchunk_len, d, take);
		vchunk_len += take; d += take; n -= take;
		if (vchunk_len == (int)sizeof(vchunk)) vflush(0);
	}
}
static void vputs(const char* s) { vput((const uint8_t*)s, strlen(s)); }
static void send_voice(int nsamp) // rec_buf holds nsamp mono samples @22050
{
	int wav_bytes = 44 + nsamp * 2;
	uint8_t hdr[44];
	memcpy(hdr, "RIFF", 4); memcpy(hdr + 8, "WAVEfmt ", 8);
	memcpy(hdr + 36, "data", 4);
	uint32_t v32; uint16_t v16;
	v32 = 36 + nsamp * 2; memcpy(hdr + 4, &v32, 4);
	v32 = 16; memcpy(hdr + 16, &v32, 4);
	v16 = 1; memcpy(hdr + 20, &v16, 2); // PCM
	v16 = 1; memcpy(hdr + 22, &v16, 2); // mono
	v32 = 22050; memcpy(hdr + 24, &v32, 4);
	v32 = 22050 * 2; memcpy(hdr + 28, &v32, 4);
	v16 = 2; memcpy(hdr + 32, &v16, 2);
	v16 = 16; memcpy(hdr + 34, &v16, 2);
	v32 = nsamp * 2; memcpy(hdr + 40, &v32, 4);

	voice_stream = next_stream++;
	const char* hdrs[][2] = {{"Content-Type", "application/json"}, {"x-app-id", "musegadget"}};
	send_request(voice_stream, 0, "POST", "/chat/stream", hdrs, 2, NULL, 0, 0);
	vchunk_len = 0;
	vputs("{\"message\":\"\",\"device_id\":\""); vputs(node_id);
	vputs("\",\"items\":[{\"type\":\"file\",\"mime_type\":\"audio/wav\","
		"\"filename\":\"voice_note.wav\",\"data_base64\":\"");
	// base64 of hdr+samples, streamed
	static char b64out[12288];
	int bo = 0, carry_n = 0; uint8_t carry[3];
	const uint8_t* parts[2] = {hdr, (const uint8_t*)rec_buf};
	int plens[2] = {44, nsamp * 2};
	for (int part = 0; part < 2; part++) {
		const uint8_t* d = parts[part]; int n = plens[part], i = 0;
		while (i < n) {
			while (carry_n < 3 && i < n) carry[carry_n++] = d[i++];
			if (carry_n == 3) {
				uint32_t v = (carry[0] << 16) | (carry[1] << 8) | carry[2];
				b64out[bo++] = b64[v >> 18]; b64out[bo++] = b64[(v >> 12) & 63];
				b64out[bo++] = b64[(v >> 6) & 63]; b64out[bo++] = b64[v & 63];
				carry_n = 0;
				if (bo > (int)sizeof(b64out) - 8) { vput((uint8_t*)b64out, bo); bo = 0; }
			}
		}
	}
	if (carry_n) {
		uint32_t v = carry[0] << 16;
		if (carry_n == 2) v |= carry[1] << 8;
		b64out[bo++] = b64[v >> 18]; b64out[bo++] = b64[(v >> 12) & 63];
		b64out[bo++] = carry_n == 2 ? b64[(v >> 6) & 63] : '=';
		b64out[bo++] = '=';
	}
	if (bo) vput((uint8_t*)b64out, bo);
	vputs("\"}],\"session_id\":\"" SESSION_ID "\"}");
	vflush(1);
	sent_once = 1;
	add_msg(ROLE_LEO, "（音声メッセージ）");
	logint("voice sent bytes=", wav_bytes, "");
}
static void rec_stop_send(void)
{
	if (!recording) return;
	recording = 0;
	int n = rec_len;
	logint("recorded samples=", n, "");
	if (n < REC_RATE / 3) { logline("too short"); return; }
	if (state != ST_LIVE) { logline("not connected, dropped"); return; }
	int nsamp = n / 2; // downsample x2, average pairs
	for (int i = 0; i < nsamp; i++)
		rec_buf[i] = (int16_t)(((int)rec_buf[2 * i] + rec_buf[2 * i + 1]) / 2);
	logline("sending voice...");
	send_voice(nsamp);
}
static void on_live(void)
{
	state = ST_LIVE; registered = 0; subscribed = 0; ctrl_len = 0; line_len = 0;
	next_stream = 1;
	control_stream = next_stream++;
	send_request(control_stream, 6, "POST", "/api/gadget/control", NULL, 0, NULL, 0, 0);
	send_register();
	send_subscribe();
	last_ping = pd->system->getCurrentTimeMilliseconds();
}
static void ctrl_feed(const uint8_t* data, int len)
{
	if (ctrl_len + len > (int)sizeof(ctrl_buf)) ctrl_len = 0;
	memcpy(ctrl_buf + ctrl_len, data, len); ctrl_len += len;
	while (ctrl_len >= 4) {
		int mlen = ctrl_buf[0] | (ctrl_buf[1] << 8) | (ctrl_buf[2] << 16) | ((uint32_t)ctrl_buf[3] << 24);
		if (mlen < 0 || mlen > 262144) { ctrl_len = 0; return; }
		if (ctrl_len < 4 + mlen) return;
		if (mlen > 0) {
			static char m[4096];
			int take = mlen < 4095 ? mlen : 4095;
			memcpy(m, ctrl_buf + 4, take); m[take] = 0;
			if (strstr(m, "link.invoke")) {
				char id[64];
				if (json_str(m, "id", id, sizeof(id))) {
					static char resp[256]; int o = 0;
					#define RAPP(s) do { int l = strlen(s); memcpy(resp + o, s, l); o += l; } while (0)
					RAPP("{\"type\":\"res\",\"id\":\""); RAPP(id);
					RAPP("\",\"ok\":false,\"error\":\"no commands\"}");
					#undef RAPP
					static uint8_t fr[260];
					fr[0] = o; fr[1] = o >> 8; fr[2] = o >> 16; fr[3] = o >> 24;
					memcpy(fr + 4, resp, o);
					send_body_chunk(control_stream, 6, fr, o + 4, 0);
				}
			} else if (!registered) { registered = 1; logline("registered OK"); }
		}
		memmove(ctrl_buf, ctrl_buf + 4 + mlen, ctrl_len - 4 - mlen);
		ctrl_len -= 4 + mlen;
	}
}
static void chat_line(char* line)
{
	if (!strstr(line, "delta.text_append")) return;
	// payload text: last "text":"..." in line
	char text[1024]; int found = 0;
	const char* p = line;
	while (1) {
		char tmp[1024];
		const char* hit = strstr(p, "\"text\"");
		if (!hit) break;
		if (json_str(hit, "text", tmp, sizeof(tmp))) { strcpy(text, tmp); found = 1; }
		p = hit + 6;
	}
	if (found && text[0]) muse_say(text);
}
static void chat_feed(const uint8_t* data, int len)
{
	for (int i = 0; i < len; i++) {
		if (data[i] == '\n') {
			line_buf[line_len] = 0;
			if (line_len) chat_line(line_buf);
			line_len = 0;
		} else if (line_len < (int)sizeof(line_buf) - 1) line_buf[line_len++] = data[i];
	}
}
// inbound ServiceFrame dispatch
static void handle_frame(const uint8_t* d, int len)
{
	int off = 0, field, wire, vlen; uint64_t var; const uint8_t* val;
	int stream = 0, kind = 0; const uint8_t* body = NULL; int blen = 0, status = 0;
	while ((off = pb_read(d, len, off, &field, &wire, &var, &val, &vlen)) >= 0) {
		if (field == 1 && wire == 0) stream = (int)var;
		else if (wire == 2 && field >= 2 && field <= 5) {
			kind = field;
			int o2 = 0, f2, w2, vl2; uint64_t var2; const uint8_t* val2;
			while ((o2 = pb_read(val, vlen, o2, &f2, &w2, &var2, &val2, &vl2)) >= 0) {
				if (kind == 3 && f2 == 1 && w2 == 0) status = (int)var2;
				if (kind == 3 && f2 == 3 && w2 == 2) { body = val2; blen = vl2; }
				if (kind == 4 && f2 == 1 && w2 == 2) { body = val2; blen = vl2; }
			}
		}
		if (off >= len) break;
	}
	if (kind == 3) { // response head
		logint("stream status=", status, "");
		if (stream == subscribe_stream) {
			if (status >= 200 && status < 300) { subscribed = 1; logline("subscribed, A: hello"); }
			else if (!sent_once) { logline("fresh chat, send first"); send_chat("hello from playdate"); send_subscribe(); }
		}
	}
	if (body && blen) {
		if (stream == control_stream) ctrl_feed(body, blen);
		else if (stream == subscribe_stream) chat_feed(body, blen);
	}
}
static void handle_ws_msg(uint8_t* data, int len)
{
	if (state == ST_NOISE2) {
		if (noise_read_msg2(data, len)) on_live();
		else state = ST_DONE;
		return;
	}
	if (state != ST_LIVE) return;
	if (!aes_gcm_dec(recv_key, recv_nonce, NULL, 0, data, len)) { logline("decrypt fail"); return; }
	recv_nonce++;
	int plen = len - 16;
	// NoiseTransportFrame: field4 payload = ServiceResponse{field1 payload=ServiceFrame}
	int off = 0, field, wire, vlen; uint64_t var; const uint8_t* val;
	const uint8_t* payload = NULL; int paylen = 0;
	while ((off = pb_read(data, plen, off, &field, &wire, &var, &val, &vlen)) >= 0) {
		if (field == 4 && wire == 2) { payload = val; paylen = vlen; }
		if (off >= plen) break;
	}
	if (!payload) return;
	off = 0;
	while ((off = pb_read(payload, paylen, off, &field, &wire, &var, &val, &vlen)) >= 0) {
		if (field == 1 && wire == 2) handle_frame(val, vlen);
		if (off >= paylen) break;
	}
}

// ---- main loop ----
static void begin(void)
{
	sent_once = 0;
	set_status("接続中");
	unsigned int now = (unsigned int)pd->system->getSecondsSinceEpoch(NULL);
	if (saved_at && now - (unsigned int)saved_at < 3 * 3600) start_http(1);
	else start_http(0);
}
static int update(void* userdata)
{
	(void)userdata;
	PDButtons pushed, released;
	pd->system->getButtonState(NULL, &pushed, &released);
	if (pushed & kButtonB) rec_start();
	if (released & kButtonB) rec_stop_send();
	if (pushed & kButtonA) {
		if (state == ST_LIVE) send_chat("hello from playdate");
		else if (state == ST_DONE || state == ST_IDLE) begin();
	}
	float crank = pd->system->getCrankChange();
	if (crank != 0) {
		scroll_px += (int)(crank * 0.6f);
		int max = chat_total_h() - CHAT_VIEW_H;
		if (max < 0) max = 0;
		if (scroll_px < 0) scroll_px = 0;
		if (scroll_px > max) scroll_px = max;
		follow_bottom = scroll_px >= max - 2;
	}
	// poll socket
	if (conn && state != ST_DONE && state != ST_IDLE) {
		int avail = pd->network->tcp->getBytesAvailable(conn);
		while (avail > 0 && rxlen < RX_CAP) {
			int want = RX_CAP - rxlen; if (want > avail) want = avail;
			int n = pd->network->tcp->read(conn, rxbuf + rxlen, want);
			if (n <= 0) break;
			rxlen += n;
			avail = pd->network->tcp->getBytesAvailable(conn);
		}
		if (state == ST_WS_UPGRADE && rxlen >= 12) {
			rxbuf[rxlen < RX_CAP ? rxlen : RX_CAP - 1] = 0;
			char* end = strstr((char*)rxbuf, "\r\n\r\n");
			if (end) {
				int status = atoi((char*)rxbuf + 9);
				logint("upgrade status=", status, "");
				int hdrlen = end + 4 - (char*)rxbuf;
				memmove(rxbuf, rxbuf + hdrlen, rxlen - hdrlen);
				rxlen -= hdrlen;
				if (status == 101) noise_send_msg1();
				else state = ST_DONE;
			}
		} else if (state == ST_NOISE2 || state == ST_LIVE) {
			int used = ws_parse();
			if (used > 0) { memmove(rxbuf, rxbuf + used, rxlen - used); rxlen -= used; }
		}
		if (state == ST_LIVE) {
			unsigned int now = pd->system->getCurrentTimeMilliseconds();
			if (now - last_ping > 20000) { ws_send((const uint8_t*)"", 0, 9); last_ping = now; }
		}
		if ((state == ST_HTTP || state == ST_WS_UPGRADE || state == ST_NOISE2) &&
			pd->system->getCurrentTimeMilliseconds() > conn_deadline) {
			logline("timeout, A: retry"); state = ST_DONE;
		}
	}
	// ---- draw ---- white base, black text (v0.4.1)
	pd->graphics->clear(kColorWhite);
	pd->graphics->setFont(font);
	pd->graphics->setDrawMode(kDrawModeCopy);
	// header: title | status pill | time + battery, white bg
	pd->graphics->drawText("Playdate Muse", 13, kASCIIEncoding, 8, 6);
	{
		int live = state == ST_LIVE && registered;
		int sw = pd->graphics->getTextWidth(font, status_text, strlen(status_text), kUTF8Encoding, 0);
		int px = 150;
		pd->graphics->drawRoundRect(px, 4, sw + 30, 22, 11, 1, kColorBlack);
		if (live) pd->graphics->fillEllipse(px + 8, 10, 10, 10, 0, 360, kColorBlack);
		else pd->graphics->drawEllipse(px + 8, 10, 10, 10, 1, 0, 360, kColorBlack);
		pd->graphics->drawText(status_text, strlen(status_text), kUTF8Encoding, px + 23, 6);
		// clock + battery, right aligned
		struct PDDateTime dt;
		pd->system->convertEpochToDateTime(pd->system->getSecondsSinceEpoch(NULL), &dt);
		int batt = (int)(pd->system->getBatteryPercentage() + 0.5f);
		char tb[24]; int ti = 0;
		tb[ti++] = '0' + dt.hour / 10; tb[ti++] = '0' + dt.hour % 10; tb[ti++] = ':';
		tb[ti++] = '0' + dt.minute / 10; tb[ti++] = '0' + dt.minute % 10;
		tb[ti++] = ' '; tb[ti++] = ' ';
		if (batt >= 100) tb[ti++] = '1';
		if (batt >= 10) tb[ti++] = '0' + (batt / 10) % 10;
		tb[ti++] = '0' + batt % 10; tb[ti++] = '%'; tb[ti] = 0;
		int tw = pd->graphics->getTextWidth(font, tb, ti, kASCIIEncoding, 0);
		pd->graphics->drawText(tb, ti, kASCIIEncoding, 392 - tw, 6);
	}
	pd->graphics->fillRect(0, 29, 400, 2, kColorBlack);
	// left rail: avatar native size (no scaling), name, status
	pd->graphics->drawLine(84, 31, 84, 214, 1, kColorBlack);
	if (avatar) {
		unsigned int t = pd->system->getCurrentTimeMilliseconds();
		int bob = (t / 600) % 2 ? 2 : 0;
		pd->graphics->drawBitmap(avatar, 6, 38 + bob, kBitmapUnflipped);
	}
	{
		int nw = pd->graphics->getTextWidth(font, "Muse", 4, kASCIIEncoding, 0);
		pd->graphics->drawText("Muse", 4, kASCIIEncoding, (84 - nw) / 2, 130);
		int sw = pd->graphics->getTextWidth(font, status_text, strlen(status_text), kUTF8Encoding, 0);
		if (sw <= 80)
			pd->graphics->drawText(status_text, strlen(status_text), kUTF8Encoding, (84 - sw) / 2, 152);
		if (recording) {
			unsigned int t = pd->system->getCurrentTimeMilliseconds();
			if ((t / 500) % 2 == 0) pd->graphics->fillEllipse(18, 178, 12, 12, 0, 360, kColorBlack);
			else pd->graphics->drawEllipse(18, 178, 12, 12, 1, 0, 360, kColorBlack);
			pd->graphics->drawText("REC", 3, kASCIIEncoding, 36, 176);
		}
	}
	// chat bubbles, clipped to chat area
	pd->graphics->setClipRect(85, 31, 315, 183);
	int y = 36 - scroll_px;
	for (int i = 0; i < nmsgs; i++) {
		Msg* m = &msgs[i];
		int bw = 0;
		for (int j = 0; j < m->nlines; j++) if (m->widths[j] > bw) bw = m->widths[j];
		bw += 20;
		if (y + m->height > 31 && y < 214) {
			if (m->role == ROLE_SYS) {
				int tw = bw - 20;
				pd->graphics->drawLine(92, y + 10, 92 + (288 - tw) / 2 - 6, y + 10, 1, kColorBlack);
				pd->graphics->drawText(m->lines[0], strlen(m->lines[0]), kUTF8Encoding,
					92 + (288 - tw) / 2, y + 1);
				pd->graphics->drawLine(92 + (288 + tw) / 2 + 6, y + 10, 380, y + 10, 1, kColorBlack);
			} else if (m->role == ROLE_LEO) {
				int bx = 392 - bw;
				pd->graphics->fillRoundRect(bx, y, bw, m->height, 8, kColorWhite);
				pd->graphics->drawRoundRect(bx, y, bw, m->height, 8, 2, kColorBlack);
				for (int j = 0; j < m->nlines; j++)
					pd->graphics->drawText(m->lines[j], strlen(m->lines[j]), kUTF8Encoding, bx + 10, y + 6 + j * LINE_H);
			} else {
				pd->graphics->fillRoundRect(92, y, bw, m->height, 8, kColorWhite);
				pd->graphics->drawRoundRect(92, y, bw, m->height, 8, 1, kColorBlack);
				for (int j = 0; j < m->nlines; j++)
					pd->graphics->drawText(m->lines[j], strlen(m->lines[j]), kUTF8Encoding, 102, y + 6 + j * LINE_H);
			}
		}
		y += m->height + 7;
	}
	pd->graphics->clearClipRect();
	if (!follow_bottom && chat_total_h() > CHAT_VIEW_H)
		pd->graphics->drawText("v", 1, kASCIIEncoding, 384, 192);
	// REC overlay: white box, black text
	if (recording) {
		pd->graphics->fillRoundRect(104, 80, 232, 72, 10, kColorWhite);
		pd->graphics->drawRoundRect(104, 80, 232, 72, 10, 2, kColorBlack);
		unsigned int t = pd->system->getCurrentTimeMilliseconds();
		if ((t / 500) % 2 == 0) pd->graphics->fillEllipse(122, 96, 16, 16, 0, 360, kColorBlack);
		else pd->graphics->drawEllipse(122, 96, 16, 16, 1, 0, 360, kColorBlack);
		char rb[24]; int ri = 0; const char* rp = "REC ";
		while (*rp) rb[ri++] = *rp++;
		int sec = rec_len / REC_RATE;
		rb[ri++] = '0' + sec / 60; rb[ri++] = ':';
		rb[ri++] = '0' + (sec % 60) / 10; rb[ri++] = '0' + sec % 10;
		rb[ri] = 0;
		pd->graphics->drawText(rb, ri, kASCIIEncoding, 148, 96);
		pd->graphics->drawText("離したら送信", strlen("離したら送信"), kUTF8Encoding, 148, 116);
		int lvl = rec_peak * 196 / 32768;
		if (lvl > 196) lvl = 196;
		pd->graphics->drawRect(122, 138, 196, 7, kColorBlack);
		if (lvl > 0) pd->graphics->fillRect(123, 139, lvl - 1 > 0 ? lvl - 1 : 1, 5, kColorBlack);
		rec_peak = rec_peak * 3 / 4;
	}
	// footer hints
	pd->graphics->fillRect(0, 214, 400, 1, kColorBlack);
	pd->graphics->drawText("A:hello   B長押し:録音   crank:scroll", strlen("A:hello   B長押し:録音   crank:scroll"), kUTF8Encoding, 8, 219);
	return 1;
}
// HTTP completion is detected via connection-closed callback chain:
// Playdate calls closed cb; we hook by checking state in a wrapper.
static void http_closed_hook(TCPConnection* c, PDNetErr err)
{
	(void)err;
	// drain remaining
	int avail = pd->network->tcp->getBytesAvailable(c);
	while (avail > 0 && rxlen < RX_CAP) {
		int n = pd->network->tcp->read(c, rxbuf + rxlen, RX_CAP - rxlen);
		if (n <= 0) break;
		rxlen += n;
		avail = pd->network->tcp->getBytesAvailable(c);
	}
	if (state == ST_HTTP) { http_done(); return; }
	conn_closed_cb(c, err);
}

#ifdef _WINDLL
__declspec(dllexport)
#endif
int eventHandler(PlaydateAPI* playdate, PDSystemEvent event, uint32_t arg)
{
	(void)arg;
	if (event == kEventInit) {
		pd = playdate;
		const char* err;
		font = pd->graphics->loadFont("fonts/jp16", &err);
		if (!font) font = pd->graphics->loadFont("/System/Fonts/Asheville-Sans-14-Bold.pft", &err);
		if (!font) pd->system->error("font load failed");
		avatar = pd->graphics->loadBitmap("avatar", &err);
		seed_rng();
		pd->system->setUpdateCallback(update, NULL);
		logline("boot v0.4.1");
		add_msg(ROLE_MUSE, "やっほー。B長押しで喋って、離したら送信やで。");
		if (load_state()) begin();
		else state = ST_DONE;
	}
	return 0;
}
