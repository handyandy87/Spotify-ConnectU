#!/usr/bin/env python3
# Writes test/vectors/zeroconf.txt: the phone's side of a zeroconf pairing, worked out offline from
# fixed keys and a fixed IV with the algorithm librespot's discovery server and
# Credentials::with_blob undo, plus checks for the primitives under it. Every key, name and login
# in here is made up. Needs pycryptodome.
#
# usage: python3 test/zeroconf-vectors.py > test/vectors/zeroconf.txt

import base64
import hashlib
import hmac
import sys

from Crypto.Cipher import AES
from Crypto.Util import Counter

PRIME = int(
    "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74"
    "020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437"
    "4fe1356d6d51c245e485b576625e7ec6f44c42e9a63a3620ffffffffffffffff", 16)


def made_up(label, size):
    # Bytes that are fixed for a label and look random: SHA-1 in counter mode.
    out = b""
    counter = 0
    while len(out) < size:
        out += hashlib.sha1(f"{label}/{counter}".encode()).digest()
        counter += 1
    return out[:size]


def be(n):
    # Big-endian with no leading zero bytes, as librespot's to_bytes_be gives it.
    return n.to_bytes((n.bit_length() + 7) // 8, "big") if n else b""


def varint(n):
    return bytes([n]) if n < 0x80 else bytes([(n & 0x7f) | 0x80, n >> 7])


def ecb(key, data, encrypt):
    c = AES.new(key, AES.MODE_ECB)
    return c.encrypt(data) if encrypt else c.decrypt(data)


def ctr(key, iv, data):
    # The whole IV is one 128-bit big-endian counter.
    counter = Counter.new(128, initial_value=int.from_bytes(iv, "big"))
    return AES.new(key, AES.MODE_CTR, counter=counter).encrypt(data)


def login_blob(device_id, user, auth_type, auth_data):
    # The plain login blob, padded with zeros to whole blocks, then the steps with_blob undoes.
    plain = b"\x49" + varint(len(user)) + user + b"\x50" + varint(auth_type) + b"\x51" + varint(len(auth_data)) + auth_data
    plain += b"\0" * (-len(plain) % 16)
    secret = hashlib.sha1(device_id).digest()
    key = hashlib.pbkdf2_hmac("sha1", secret, user, 256, 20)
    key = hashlib.sha1(key).digest() + (20).to_bytes(4, "big")
    # Decrypting XORs byte i with byte i - 16 of the ECB output, from the end down, so the ECB
    # input is built from the front.
    d = bytearray(plain)
    for i in range(16, len(d)):
        d[i] ^= d[i - 16]
    return base64.b64encode(ecb(key, bytes(d), True))


def outer_blob(shared, iv, text):
    base = hashlib.sha1(shared).digest()[:16]
    checksum_key = hmac.new(base, b"checksum", hashlib.sha1).digest()
    encryption_key = hmac.new(base, b"encryption", hashlib.sha1).digest()[:16]
    cipher = ctr(encryption_key, iv, text)
    return iv + cipher + hmac.new(checksum_key, cipher, hashlib.sha1).digest()


def case(name, device_private, client_private, device_id, user, auth_type, auth_data, iv):
    dpriv = int.from_bytes(device_private, "big")
    cpriv = int.from_bytes(client_private, "big")
    dpub = pow(2, dpriv, PRIME)
    cpub = pow(2, cpriv, PRIME)
    shared = be(pow(cpub, dpriv, PRIME))
    assert shared == be(pow(dpub, cpriv, PRIME))
    text = login_blob(device_id, user, auth_type, auth_data)
    blob = outer_blob(shared, iv, text)
    print(f"[{name}]")
    print("device_private", device_private.hex())
    print("device_public", be(dpub).hex())
    print("device_public_b64", base64.b64encode(be(dpub)).decode())
    print("device_id", device_id.decode())
    print("client_key_b64", base64.b64encode(be(cpub)).decode())
    print("shared", shared.hex())
    print("user", user.decode())
    print("blob_b64", base64.b64encode(blob).decode())
    print("inner_b64", text.decode())
    print("auth_type", auth_type)
    print("auth_data", auth_data.hex())


def main():
    print("# Made by test/zeroconf-vectors.py from fixed made-up keys. No real account or device.")
    device_id = made_up("device-id", 20).hex().encode()
    device_private = made_up("device-private", 95)
    case("pair", device_private, made_up("client-private", 95), device_id, b"testuser", 1, made_up("auth", 200),
        made_up("iv", 16))

    # A client key whose shared secret starts with a zero byte, which the key derivation leaves off.
    n = 0
    while True:
        client_private = made_up(f"client-zero-{n}", 95)
        shared = pow(pow(2, int.from_bytes(client_private, "big"), PRIME), int.from_bytes(device_private, "big"), PRIME)
        if shared.bit_length() <= 760:
            break
        n += 1
    case("zero", device_private, client_private, device_id, b"other.user", 1, made_up("auth-zero", 40),
        b"\xff" * 14 + b"\xff\xf0")

    print("[primitives]")
    data = made_up("sha1", 1000)
    print("sha1_input", data.hex())
    print("sha1", hashlib.sha1(data).hexdigest())
    print("hmac_key", made_up("hmac-key", 80).hex())
    print("hmac", hmac.new(made_up("hmac-key", 80), data, hashlib.sha1).hexdigest())
    print("pbkdf2", hashlib.pbkdf2_hmac("sha1", b"password", b"salt", 4096, 25).hex())
    key192 = made_up("aes192", 24)
    plain = made_up("aes-plain", 64)
    print("aes192_key", key192.hex())
    print("aes_plain", plain.hex())
    print("aes192_ecb", ecb(key192, plain, True).hex())
    key128 = made_up("aes128", 16)
    iv = b"\x00" * 8 + b"\xff" * 7 + b"\xfe"
    print("aes128_key", key128.hex())
    print("ctr_iv", iv.hex())
    print("aes128_ctr", ctr(key128, iv, plain[:50]).hex())
    for bits in (768, 1024):
        modulus = int.from_bytes(made_up(f"mod{bits}", bits // 8), "big") | 1 | (1 << (bits - 1))
        base = int.from_bytes(made_up(f"base{bits}", bits // 8 + 4), "big")
        exponent = int.from_bytes(made_up(f"exp{bits}", bits // 8), "big")
        print(f"mod{bits}", be(modulus).hex())
        print(f"base{bits}", be(base % (1 << bits)).hex())
        print(f"exp{bits}", be(exponent).hex())
        print(f"pow{bits}", be(pow(base % (1 << bits), exponent, modulus)).hex())


if __name__ == "__main__":
    sys.exit(main())
