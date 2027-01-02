#!/bin/sh
set -eu

work=$(mktemp -d "${TMPDIR:-/tmp}/hearth-vector.XXXXXX")
trap 'rm -rf "$work"' EXIT

hex_of_file() {
    basenc --base16 -w 0 "$1"
}

hex_of_text() {
    printf '%s' "$1" > "$work/text"
    hex_of_file "$work/text"
}

write_hex() {
    printf '%s' "$1" > "$work/hex"
    basenc --base16 -d "$work/hex" > "$2"
}

u64_be_hex() {
    printf '%016X' "$1"
}

length_le_hex() {
    remaining=$((${#1} / 2))
    count=0
    while [ "$count" -lt 8 ]; do
        printf '%02X' $((remaining % 256))
        remaining=$((remaining / 256))
        count=$((count + 1))
    done
}

pad16_hex() {
    printf '%s' "$1"
    padding=$(((16 - ${#1} / 2 % 16) % 16))
    while [ "$padding" -gt 0 ]; do
        printf '00'
        padding=$((padding - 1))
    done
}

chacha20() {
    openssl enc -chacha20 -K "$message_key" -iv "$1$nonce" -in "$2" -out "$3"
}

version=01
key_id=$(hex_of_text "hearth-key-id-01")
chain_key=$(hex_of_text "hearth-chain-key-for-the-vector1")
signing_seed=$(hex_of_text "hearth-sender-test-seed-00000001")
salt=E220A8397B1DCDAF6E789E6A
epoch=$(u64_be_hex 7)
index=$(u64_be_hex 3)
channel=$(u64_be_hex 10)
thread=$(u64_be_hex 20)
author=$(u64_be_hex 30)
device=$(u64_be_hex 40)
purpose_message=00
target=$(u64_be_hex 0)
sent_at_ms=$(u64_be_hex 1700000000000)
plaintext=$(hex_of_text "golden vector")
signature_domain=$(hex_of_text "hearth-message-v1")

header=$version$key_id$epoch$index$salt
aad=$version$key_id$epoch$index$channel$thread$author$device$purpose_message$target

openssl kdf -keylen 44 -kdfopt digest:SHA256 -kdfopt "hexkey:$chain_key" -kdfopt "hexsalt:$salt" \
    -kdfopt "hexinfo:$key_id$epoch$index" -binary -out "$work/material" HKDF
head -c 32 "$work/material" > "$work/message_key"
tail -c 12 "$work/material" > "$work/nonce"
message_key=$(hex_of_file "$work/message_key")
nonce=$(hex_of_file "$work/nonce")

write_hex "$sent_at_ms$plaintext" "$work/payload"
chacha20 01000000 "$work/payload" "$work/encrypted"
encrypted=$(hex_of_file "$work/encrypted")

head -c 32 /dev/zero > "$work/zeros"
chacha20 00000000 "$work/zeros" "$work/poly1305_key"
poly1305_key=$(hex_of_file "$work/poly1305_key")
padded_aad=$(pad16_hex "$aad")
padded_encrypted=$(pad16_hex "$encrypted")
aad_length=$(length_le_hex "$aad")
encrypted_length=$(length_le_hex "$encrypted")
write_hex "$padded_aad$padded_encrypted$aad_length$encrypted_length" "$work/authenticated"
openssl mac -macopt "hexkey:$poly1305_key" -in "$work/authenticated" -binary -out "$work/tag" POLY1305
tag=$(hex_of_file "$work/tag")

ed25519_der_prefix=302E020100300506032B657004220420
write_hex "$ed25519_der_prefix$signing_seed" "$work/signing_key.der"
write_hex "$signature_domain$aad$salt$encrypted$tag" "$work/signed"
openssl pkeyutl -sign -rawin -keyform DER -inkey "$work/signing_key.der" -in "$work/signed" -out "$work/signature"
signature=$(hex_of_file "$work/signature")

write_hex "$header$encrypted$tag$signature" "$work/sealed"
sealed=$(basenc --base64url -w 0 "$work/sealed")
printf '%s\n' "${sealed%%=*}"
