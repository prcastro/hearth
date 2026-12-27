import struct, base64
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey


def hkdf(salt, ikm, info, n):
    return HKDF(hashes.SHA256(), n, salt, info).derive(ikm)


key_id = b"hearth-key-id-01"
chain = b"hearth-chain-key-for-the-vector1"
seed = b"hearth-sender-test-seed-00000001"
assert len(key_id) == 16 and len(chain) == 32
epoch, index, sent_at = 7, 3, 1_700_000_000_000
q = lambda x: struct.pack(">Q", x)
header = b"\x01" + key_id + q(epoch) + q(index)
material = hkdf(b"hearth sender chain v1", chain, key_id + q(epoch) + q(index), 76)
message_key = material[:32]
nonce = material[32:44]
aad = header + q(10) + q(20) + q(30) + q(40) + b"\x00" + q(0)
payload = q(sent_at) + b"golden vector"
ciphertext = ChaCha20Poly1305(message_key).encrypt(nonce, payload, aad)
signed = b"hearth-message-v1" + aad + ciphertext
signature = Ed25519PrivateKey.from_private_bytes(seed).sign(signed)
print(base64.urlsafe_b64encode(header + ciphertext + signature).decode().rstrip("="))
