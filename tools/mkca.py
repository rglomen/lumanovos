#!/usr/bin/env python3
"""
LumanovOS Kök Sertifika Makamı (Root CA) Derleyicisi
Sistemdeki PEM sertifika demetini (/etc/ssl/cert.pem) okuyarak:
  1. LumanovOS yerel libc TLS istemcisi için ikili `/etc/sertifikalar.lca` deposunu,
  2. Linux uyumluluk katmanı uygulamaları için `/etc/ssl/certs/ca-certificates.crt` dosyasını üretir.

İkili `.lca` biçimi:
  Başlık (16 bayt):
    magic[4] = "LCA1"
    count    : uint32 (kök sertifika sayısı)
    reserved : uint64 (0)
  Her kayıt:
    subj_len : uint16 (ham X.509 Subject SEQUENCE DER bayt uzunluğu)
    key_type : uint8  (1 = RSA, 2 = EC P-256, 3 = EC P-384)
    cn_len   : uint8  (okunabilir kurum/CN adı uzunluğu)
    k1_len   : uint16 (RSA modül n veya EC X koordinatı uzunluğu)
    k2_len   : uint16 (RSA üs e veya EC Y koordinatı uzunluğu)
    subj[subj_len]
    cn[cn_len]
    k1[k1_len]
    k2[k2_len]
"""
import base64
import os
import struct
import sys

OID_RSA       = bytes([0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01])
OID_EC        = bytes([0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01])
OID_P256      = bytes([0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07])
OID_P384      = bytes([0x2B, 0x81, 0x04, 0x00, 0x22])
OID_CN        = bytes([0x55, 0x04, 0x03])
OID_ORG       = bytes([0x55, 0x04, 0x0A])


def read_tlv(buf: bytes, off: int):
    if off >= len(buf):
        raise ValueError("ASN.1 EOF")
    tag = buf[off]
    hdr_start = off
    off += 1
    if off >= len(buf):
        raise ValueError("ASN.1 len EOF")
    b = buf[off]
    off += 1
    if b < 0x80:
        length = b
    else:
        nbytes = b & 0x7F
        if nbytes == 0 or off + nbytes > len(buf):
            raise ValueError("ASN.1 bad len")
        length = int.from_bytes(buf[off:off + nbytes], "big")
        off += nbytes
    if off + length > len(buf):
        raise ValueError("ASN.1 truncated")
    val = buf[off:off + length]
    raw = buf[hdr_start:off + length]
    return tag, val, raw, off + length


def strip_uint(b: bytes) -> bytes:
    while len(b) > 1 and b[0] == 0:
        b = b[1:]
    return b


def extract_dn_label(subj_val: bytes) -> str:
    cn = ""
    org = ""
    off = 0
    while off < len(subj_val):
        tag, rdn_val, _, off = read_tlv(subj_val, off)
        if tag != 0x31:
            continue
        roff = 0
        while roff < len(rdn_val):
            stag, atv_val, _, roff = read_tlv(rdn_val, roff)
            if stag != 0x30:
                continue
            otag, oid_val, _, next_a = read_tlv(atv_val, 0)
            if otag != 0x06 or next_a >= len(atv_val):
                continue
            _, sval, _, _ = read_tlv(atv_val, next_a)
            try:
                txt = sval.decode("utf-8", errors="ignore").strip()
            except Exception:
                txt = ""
            if oid_val == OID_CN and txt:
                cn = txt
            elif oid_val == OID_ORG and txt and not org:
                org = txt
    label = cn or org or "Root CA"
    return label[:60]


def parse_root_cert(der: bytes):
    tag, cert_val, _, _ = read_tlv(der, 0)
    if tag != 0x30:
        return None
    tag, tbs_val, _, _ = read_tlv(cert_val, 0)
    if tag != 0x30:
        return None

    off = 0
    # Optional [0] version
    if off < len(tbs_val) and tbs_val[off] == 0xA0:
        _, _, _, off = read_tlv(tbs_val, off)
    # serialNumber
    _, _, _, off = read_tlv(tbs_val, off)
    # signature AlgorithmIdentifier
    _, _, _, off = read_tlv(tbs_val, off)
    # issuer Name
    _, _, _, off = read_tlv(tbs_val, off)
    # validity
    _, _, _, off = read_tlv(tbs_val, off)
    # subject Name (keep exact DER raw bytes for byte-exact issuer==subject chain matching!)
    stag, subj_val, subj_raw, off = read_tlv(tbs_val, off)
    if stag != 0x30:
        return None
    # subjectPublicKeyInfo
    pktag, spki_val, _, _ = read_tlv(tbs_val, off)
    if pktag != 0x30:
        return None

    atag, alg_val, _, spki_off = read_tlv(spki_val, 0)
    if atag != 0x30:
        return None
    btag, bit_val, _, _ = read_tlv(spki_val, spki_off)
    if btag != 0x03 or len(bit_val) < 2 or bit_val[0] != 0:
        return None
    pk_bits = bit_val[1:]

    otag, oid, _, alg_off = read_tlv(alg_val, 0)
    if otag != 0x06:
        return None

    label = extract_dn_label(subj_val)

    if oid == OID_RSA:
        rtag, rsa_seq, _, _ = read_tlv(pk_bits, 0)
        if rtag != 0x30:
            return None
        ntag, mod_b, _, roff = read_tlv(rsa_seq, 0)
        etag, exp_b, _, _ = read_tlv(rsa_seq, roff)
        if ntag != 0x02 or etag != 0x02:
            return None
        mod_b = strip_uint(mod_b)
        exp_b = strip_uint(exp_b)
        if len(mod_b) < 256 or len(mod_b) > 512 or len(exp_b) > 8:
            return None
        return (1, subj_raw, label, mod_b, exp_b)

    if oid == OID_EC and alg_off < len(alg_val):
        ctag, curve_oid, _, _ = read_tlv(alg_val, alg_off)
        if ctag != 0x06 or len(pk_bits) < 1 or pk_bits[0] != 0x04:
            return None
        if curve_oid == OID_P256 and len(pk_bits) == 65:
            return (2, subj_raw, label, pk_bits[1:33], pk_bits[33:65])
        if curve_oid == OID_P384 and len(pk_bits) == 97:
            return (3, subj_raw, label, pk_bits[1:49], pk_bits[49:97])

    return None


def main():
    out_lca = sys.argv[1]
    out_pem = sys.argv[2] if len(sys.argv) > 2 else None
    repo_bundle = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mozilla-ca-bundle.pem")
    pem_sources = [repo_bundle, "/etc/ssl/cert.pem", "/etc/ssl/certs/ca-certificates.crt"]
    chunks = []
    for src in pem_sources:
        if os.path.exists(src):
            with open(src, "r", encoding="utf-8", errors="ignore") as f:
                chunks.append(f.read())
    pem_text = "\n".join(chunks)
    if not pem_text.strip():
        raise SystemExit("mkca: sistem PEM sertifika deposu bulunamadi")

    entries = []
    kept_pems = []
    in_cert = False
    lines = []
    seen_subj = set()

    for line in pem_text.splitlines():
        s = line.strip()
        if s == "-----BEGIN CERTIFICATE-----":
            in_cert = True
            lines = []
        elif s == "-----END CERTIFICATE-----" and in_cert:
            in_cert = False
            b64 = "".join(lines)
            try:
                der = base64.b64decode(b64)
                parsed = parse_root_cert(der)
            except Exception:
                parsed = None
            if parsed is not None:
                ktype, subj_raw, label, k1, k2 = parsed
                key_id = (subj_raw, ktype, k1)
                if key_id not in seen_subj:
                    seen_subj.add(key_id)
                    entries.append(parsed)
                    kept_pems.append("-----BEGIN CERTIFICATE-----\n" + "\n".join(lines) + "\n-----END CERTIFICATE-----\n")
        elif in_cert:
            lines.append(s)

    os.makedirs(os.path.dirname(out_lca), exist_ok=True)
    blob = bytearray()
    blob += struct.pack("<4sI8x", b"LCA1", len(entries))
    for ktype, subj_raw, label, k1, k2 in entries:
        cn_bytes = label.encode("utf-8")[:255]
        blob += struct.pack("<HBBHH", len(subj_raw), ktype, len(cn_bytes), len(k1), len(k2))
        blob += subj_raw
        blob += cn_bytes
        blob += k1
        blob += k2

    with open(out_lca, "wb") as f:
        f.write(blob)

    if out_pem:
        os.makedirs(os.path.dirname(out_pem), exist_ok=True)
        with open(out_pem, "w", encoding="utf-8") as f:
            f.write("".join(kept_pems))

    rsa_n = sum(1 for e in entries if e[0] == 1)
    ec256_n = sum(1 for e in entries if e[0] == 2)
    ec384_n = sum(1 for e in entries if e[0] == 3)
    print(f"  MKCA {out_lca}: {len(entries)} kok CA (RSA:{rsa_n}, P-256:{ec256_n}, P-384:{ec384_n}), {len(blob) // 1024} KB")


if __name__ == "__main__":
    main()
