# 39 — std.crypto in Blood 0.0.25

## Recommendation

`std.crypto` already has every primitive Hearth v1 needs: OS randomness, SHA-256/512, HMAC, HKDF, BLAKE3 (in `std.hash`), ChaCha20-Poly1305, AES-128/256-GCM (hardware AES on this arm64 host), Ed25519, X25519, and all three password hashes (Argon2id, scrypt, PBKDF2-HMAC-SHA256/512/SHA1). Use it now behind our own small `crypto` port, pin Blood 0.0.25, and never expose its types outside that port. Suggested v1: Argon2id (19 MiB, t=2, p=1, 16-byte random salt, 32-byte tag) or scrypt `interactive()` for passwords; Ed25519 seed as user/device key; X25519 + HKDF-SHA256 + AES-256-GCM with precomputed `AesGcmKey` (or ChaCha20-Poly1305) for envelopes; `std.sys.Random` for tokens/IDs; SHA-256/HMAC for signed tokens. Skip BLAKE3 for hot paths: on this host it measured ~4x slower than SHA-256. Plan a later swap to an audited native library (AWS-LC/libsodium) via `extern service` FFI: the module README says it is pre-alpha, unaudited, not for production, and that there is no service to swap implementations.

## What exists (exact signatures, Blood 0.0.25 source)

- Random: `std.sys.Random.bytes(n) -> Vec<u8> fails { std.os.Errno }` (service, `getentropy`, 256-byte chunks) `std/rand.blood:194`; `std.rand.below(n) -> u64` `std/rand.blood:305`; `std.rand.stream_bytes(seed,n)` `std/rand.blood:255`. Deterministic `std.rand.Rng` is NOT for secrets.
- SHA-256: `sha256([u8]) -> [u8;32]`, `sha256_into([u8],[u8])`, `Sha256.new()/update()/finish()/finish_into()/wipe()` `std/crypto/sha256.blood:195,173,67-165`. SHA-512/384: `sha512`, `sha384` `std/crypto/sha512.blood:708,701`. SHA-3/SHAKE also present (`std/crypto/sha3.blood`). MD5/SHA-1 legacy only.
- HMAC: `hmac_sha256(key,data) -> [u8;32]`, `hmac_sha256_verify(key,data,tag) -> bool` (also 384/512/1), streaming `HmacSha256.new/update/finish/fork` `std/crypto/hmac.blood:706,742,189-258`. HKDF: `hkdf_sha256_extract(salt,ikm) -> [u8;32]`, `hkdf_sha256_expand(prk,info,len) -> Vec<u8> fails { HkdfError }` `std/crypto/hkdf.blood:258,288`.
- BLAKE3 (separate module): `std.hash.blake3([u8]) -> [u8;32]`, `blake3_keyed([u8;32],[u8])`, `blake3_derive_key(str,[u8])`, streaming `std.hash.Blake3.new/keyed/derive_key/update/finish` `std/hash.blood:1983,2080,2106,1079-1611`.
- ChaCha20-Poly1305: `chacha20_poly1305_seal(key:[u8;32], nonce:[u8;12], aad, plain, mut out:std.bytes.Bytes) fails { AeadSealError }` (appends ciphertext+16-byte tag), `..._open(key,nonce,aad,sealed,mut out) fails { AeadOpenError }`, zero-alloc `..._seal_into(key,nonce,aad,plain,mut out)` / `..._open_into(...)` `std/crypto/chacha20_poly1305.blood:1633,1669,1647,1716`; raw `chacha20_xor` `:802`, `poly1305_mac` `:1172`.
- AES-GCM: one-shot `aes_gcm_seal(key,nonce,aad,plain,mut out)` / `aes_gcm_open(...) fails { AeadError }` `std/crypto/aes_gcm.blood:1610,1634`; preferred `AesGcmKey.new(key) fails { AeadError }`, `.seal(nonce:[u8;12],aad,plain,mut out)`, `.open(...)`, `.has_hw() -> bool`, `.seal_into(...)` `:1368,1522,1581,1420,1544`.
- Ed25519: `ed25519_keygen() -> [u8;32] needs { std.sys.Random } fails { std.os.Errno }` (seed), `ed25519_public(seed) -> [u8;32]`, `ed25519_sign_bytes(seed,msg) -> [u8;64]`, `ed25519_verify_bytes(key,msg,sig) -> SignatureCheck` (`.Valid`/`.Invalid`) `std/crypto/ed25519.blood:172,92,158,17`; `ed25519_create_key_file(path)` `:183`.
- X25519: `x25519(k:[u8;32], u:[u8;32]) -> [u8;32]`, `x25519_public(k)`, `x25519_shared(k,peer) -> [u8;32] fails { X25519Error }` (rejects all-zero low-order output), `x25519_shared_into` `std/crypto/x25519.blood:69,130,174,158`.
- Password hashes: `argon2id(password,salt,mem_kib:u32,iterations:u32,parallelism:u32,out_len:u64) -> Vec<u8> fails { Argon2Error }` and `argon2id_into(...,mut out)`; full `argon2(password,salt,secret,ad,params,out_len)` with `Argon2Params{mem_kib,iterations,parallelism,variant}`, presets `rfc9106_first/second` `std/crypto/argon2.blood:767,747,729,119,139,151`. `scrypt(password,salt,params:ScryptParams,out_len) -> Vec<u8> fails { ScryptError }`, `ScryptParams.new(log_n,r,p,max_mem=128MiB)`, presets `.interactive()` (logN=15,r=8,p=1, 32MiB), `.owasp()` (p=3) `std/crypto/scrypt.blood:429,139,152,159`. `pbkdf2_hmac_sha256(password,salt,iterations:u32,out_len) -> Vec<u8> fails { Pbkdf2Error }` + `_into`; also sha512/sha1 `std/crypto/pbkdf2.blood:195,141,268,344`.
- Extras: `std.crypto.Secret<T>` linear wrapper with wipe (`secret.blood:63-193`), `std.Redacted<T>` constant-time compare (`redacted.blood:21-58`), constant-time helpers `ct_eq/ct_select_*` (`ct.blood`), `Wipe` trait, `SipKey.random/hash13/hash24` (`siphash.blood:62,75`).
- Missing: no PHC/`$argon2id$...` string encoding, no RSA/ECDSA, no TLS key-exchange glue beyond these primitives, no audited service swap.

## Spike: exact package and code

`/tmp/opencode/hearth-r/39/min/package.blood` (no deps, no grants, no `caps`; default all caps):

```blood
Package {
    name: "crypto_min"
    entry: "main.main"
}
```

`/tmp/opencode/hearth-r/39/min/src/main.blood` (compiles and runs; full benchmark harness at `/tmp/opencode/hearth-r/39/src/main.blood`):

```blood
namespace main;

pub fn main() -> u8 needs { std.sys.Host } fails { std.crypto.AeadError, std.crypto.AeadSealError, std.crypto.AeadOpenError } {
    let salt_raw: Vec<u8> = std.sys.Random.bytes(16u64) ?? Vec.new<u8>()
    let salt: [u8; 16] = [0u8; 16]
    let _ = std.slice.copy_bytes(mut salt, salt_raw.view_of())
    let token: Vec<u8> = std.sys.Random.bytes(32u64) ?? Vec.new<u8>()
    let digest: [u8; 32] = std.crypto.sha256(token.view_of())
    let mac: [u8; 32] = std.crypto.hmac_sha256(b"key", token.view_of())
    let mac_ok: bool = std.crypto.hmac_sha256_verify(b"key", token.view_of(), mac)
    let b3: [u8; 32] = std.hash.blake3(token.view_of())
    let key: [u8; 32] = [0x11u8; 32]
    let nonce: [u8; 12] = [0x22u8; 12]
    let sealed: std.bytes.Bytes = std.bytes.Bytes.new()
    std.crypto.chacha20_poly1305_seal(key, nonce, b"ad", b"hello", mut sealed)?
    let opened: std.bytes.Bytes = std.bytes.Bytes.new()
    std.crypto.chacha20_poly1305_open(key, nonce, b"ad", sealed.view_of(), mut opened)?
    let gcm: std.bytes.Bytes = std.bytes.Bytes.new()
    let ak = std.crypto.AesGcmKey.new(key)?
    ak.seal(nonce, b"ad", b"hello", mut gcm)?
    let gcm_back: std.bytes.Bytes = std.bytes.Bytes.new()
    ak.open(nonce, b"ad", gcm.view_of(), mut gcm_back)?
    let seed: [u8; 32] = std.crypto.ed25519_keygen() ?? [0x55u8; 32]
    let pubkey: [u8; 32] = std.crypto.ed25519_public(seed)
    let sig: [u8; 64] = std.crypto.ed25519_sign_bytes(seed, b"msg")
    let sig_ok: bool = std.crypto.ed25519_verify_bytes(pubkey, b"msg", sig) is .Valid
    let shared: [u8; 32] = std.crypto.x25519_shared(seed, pubkey) ?? [0u8; 32]
    let hash: Vec<u8> = std.crypto.argon2id(b"pw", salt, 19456u32, 2u32, 1u32, 32u64) ?? Vec.new<u8>()
    let sp = std.crypto.ScryptParams.interactive()
    let sk: Vec<u8> = std.crypto.scrypt(b"pw", salt, sp, 32u64) ?? Vec.new<u8>()
    let pk: Vec<u8> = std.crypto.pbkdf2_hmac_sha256(b"pw", salt, 600000u32, 32u64) ?? Vec.new<u8>()
    let hk: Vec<u8> = std.crypto.hkdf_sha256_expand(std.crypto.hkdf_sha256_extract(b"salt", token.view_of()), b"info", 32u64) ?? Vec.new<u8>()
    let msg: str = "token=${token.len()} sha=${digest[0]} hmac=$mac_ok blake3=${b3[0]} aead=${opened.len()}/${gcm_back.len()} ed=$sig_ok x25519=${shared[0]} argon2=${hash[0]} scrypt=${sk[0]} pbkdf2=${pk[0]} hkdf=${hk[0]}\n"
    let _ = try std.sys.Stdio.write_out(std.bytes.of_str(msg))
    0u8
}
```

Run output: `token=32 sha=175 hmac=true blake3=240 aead=5/5 ed=true x25519=161 argon2=40 scrypt=59 pbkdf2=231 hkdf=168`.

## Measured numbers (Linux arm64, `--release`, single run, 2nd run within ~5%; shared host)

Full harness: `/tmp/opencode/hearth-r/39/src/main.blood`, binary `/tmp/opencode/hearth-r/39/out/crypto_release`.

- Build: full harness release 511,288 B (strip 511,280 B), cold 2.50 s after `rm -rf .blood`, warm 0.02 s; `--dev` 1,265,440 B (stripped 996,888 B), cold 0.41 s, warm 0.02 s. Minimal program: release build 4.01 s, 528,176 B. `blood check` 0.02 s warm.
- SHA-256 1 KiB: 773 ns/op, 1.32 GB/s; streaming 751 ns/KiB. SHA-512: 956 ns/KiB. HMAC-SHA256 1 KiB: 940 ns/op. HKDF-SHA256 extract+expand64: 1,265 ns. BLAKE3 1 KiB: 3,229 ns/op, 317 MB/s.
- ChaCha20-Poly1305 seal+open 1 KiB: 2,275 ns/op (~900 MB/s combined); `seal_into`+`open_into`: 2,110-2,286 ns/op.
- AES-256-GCM one-shot seal+open 1 KiB: 1,532 ns; precomputed `AesGcmKey`: 703 ns/op (2.9 GB/s), `has_hw()=true`; AES-128-GCM precomputed: 560 ns/op (3.65 GB/s).
- Ed25519: sign 37 B 21.2 us, verify 37 B 39.3 us, keygen 317 ns. X25519: public 11.9 us, scalar mult 39.4 us (agreement check true).
- KDFs: Argon2id 19 MiB t=2 p=1 28 ms (into 28 ms); Argon2id 64 MiB t=3 p=4 143 ms; scrypt `interactive()` 54 ms; scrypt `owasp()` 143 ms; PBKDF2-SHA256 100k 12 ms, 600k 73 ms. Peak RSS of full run 67 MB.
- `std.sys.Random.bytes(32)`: 303 ns/op (one getentropy syscall); `rand.below(1000)`: 302 ns/op (one 8-byte syscall); `bytes(1MiB)`: 3.53 ms (~297 MB/s, 4,096 getentropy calls); SipHash-1-3 22 B: 9 ns.
- Runtime correctness assertions passed: hmac verify true, AEAD open matched, Ed25519 verify `.Valid`, X25519 shared secrets agree.

## Risks

- **Unaudited pre-alpha**: `std/crypto/README.md:3-5` says do not use in production; APIs will change, so pin Blood and keep every call behind our crypto port. Argon2, scrypt, PBKDF2 are in none of the CI side-channel checks (`std/crypto/README.md:23-40`); scrypt's memory indexing is password-dependent by design. Blood's warning also says `--dev` builds compile `black_box` to a plain copy and must never touch real secrets.
- **Wipe limits**: traps skip `defer`, and copies can remain in registers/spills (`README.md:38-40`); use `std.crypto.Secret`/`Wipe` for key material.
- **No serialization/PHC**: Argon2/scrypt/PBKDF2 return raw tags; we must store algorithm, params, salt and tag and compare with `ct_eq` ourselves. Verify parameter caps on untrusted inputs (Argon2 `mem_kib`/iterations, scrypt `log_n`/CPU).
- **Random syscall cost**: each `Random.bytes` is a `getentropy` call (~300 ns); batch token/ID generation or use an owned CSPRNG seeded once from `std.sys.Random` if needed (not provided by std).
- **AEAD misuse**: 12-byte nonce must never repeat per key; std has no counter/nonce manager. AES-GCM is fast here only because `has_hw()` is true; on a host without AES extensions performance and timing coverage differ. `std.sys.Random` default layer is `Live`, tests need `Random.Fixed` for determinism.
