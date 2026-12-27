import struct,base64
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
def hkdf(salt,ikm,info,n): return HKDF(hashes.SHA256(),n,salt,info).derive(ikm)
key_id=b"hearth-key-id-01"; chain=b"hearth-chain-key-for-the-vector1"; seed=b"hearth-sender-test-seed-00000001"
assert len(key_id)==16 and len(chain)==32
epoch,index=7,3
q=lambda x:struct.pack(">Q",x)
mk=hkdf(b"hearth sender chain v1",chain,key_id+q(epoch)+q(index),64)[:32]
nonce=hkdf(b"hearth sender nonce v1",mk,b"",12)
head=b"\x01"+key_id+q(epoch)+q(index)
aad=head+q(10)+q(20)+q(30)+q(40)+b"\x00"+q(0)
ct=ChaCha20Poly1305(mk).encrypt(nonce,b"golden vector",aad)
sig=Ed25519PrivateKey.from_private_bytes(seed).sign(aad+ct)
print(base64.urlsafe_b64encode(head+ct+sig).decode().rstrip("="))
