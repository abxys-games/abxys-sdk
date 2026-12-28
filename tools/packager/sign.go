package packager

import (
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"crypto/x509"
	"encoding/binary"
	"encoding/pem"
	"errors"
	"fmt"
	"hash/crc32"
	"math/big"
	"os"
)

// Platform signature (see gwp_signature in sdk/include/gw/gwp.h for the format): gw pack writes an unsigned
// placeholder section at the end of the package. On release the platform fills in this section and its crc32 in
// the section directory, and the other bytes of the package do not change.
// The signed message is every byte from the start of the file up to the data of the signature section, with the
// crc32 in the directory entry of the signature section taken as 0.

const (
	SignatureSize = 128
	// SigNone is the unsigned placeholder. SigECDSAP256 is ECDSA P-256 with SHA-256 as the digest, with r and s
	// as 32 big-endian bytes each.
	SigNone      = 0
	SigECDSAP256 = 1
)

// SignatureStatus is the result of verifying a signature.
type SignatureStatus string

const (
	SigMissing    SignatureStatus = "missing"     // no signature section: the package was built by an old version of gw
	SigUnsigned   SignatureStatus = "unsigned"    // a placeholder without a signature: the package was built locally with gw pack
	SigValid      SignatureStatus = "valid"       // verified with a known platform key
	SigPlayer     SignatureStatus = "player"      // verified with the key for games by players: made by a player and listed after review (used by gw inspect)
	SigPersonal   SignatureStatus = "personal"    // verified with a known personal key: a player's own preview that has not been reviewed (used by gw inspect)
	SigUnknownKey SignatureStatus = "unknown_key" // signed, but not with a known platform key
	SigInvalid    SignatureStatus = "invalid"     // wrong signature: the package was changed, or the signature section is in the wrong place
)

// anyKeyID is the only key in the map returned by AnyKeyID. It means "verify with this public key, whatever key
// number the signature has".
const anyKeyID = ^uint32(0)

// AnyKeyID returns a map with only this public key, for verifying without looking at the key number in the
// signature. gw inspect --key uses it.
func AnyKeyID(key *ecdsa.PublicKey) map[uint32]*ecdsa.PublicKey {
	return map[uint32]*ecdsa.PublicKey{anyKeyID: key}
}

// ReadPublicKey reads an ECDSA P-256 public key in PEM format (SubjectPublicKeyInfo).
func ReadPublicKey(path string) (*ecdsa.PublicKey, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	key, err := parsePublicKey(data)
	if err != nil {
		return nil, fmt.Errorf("%s: %v", path, err)
	}
	return key, nil
}

// ParsePublicKey parses a P-256 public key in PEM format (the format of the platform keys).
func ParsePublicKey(data []byte) (*ecdsa.PublicKey, error) { return parsePublicKey(data) }

func parsePublicKey(data []byte) (*ecdsa.PublicKey, error) {
	block, _ := pem.Decode(data)
	if block == nil {
		return nil, errors.New("not a PEM file")
	}
	k, err := x509.ParsePKIXPublicKey(block.Bytes)
	if err != nil {
		return nil, err
	}
	key, ok := k.(*ecdsa.PublicKey)
	if !ok || key.Curve != elliptic.P256() {
		return nil, errors.New("not an ECDSA P-256 public key")
	}
	return key, nil
}

// platformKeyPEM holds the platform public keys of ABXYS (PEM) by number: the one in use and the spare. The
// private keys exist only in the signing service (docs/signing-keys.md). When a new spare has been generated,
// add it here and in modules/store/keys.c together.
var platformKeyPEM = map[uint32]string{
	1: `-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEIq3gNK2ETHF0Pzv4bK+tPAsWqHKL
MLQqx5Q7Rl3ks918YeNk/ChOybSdzo7M/INDc016joYc6gat5rDau9EIww==
-----END PUBLIC KEY-----
`,
	2: `-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEC7FfwEbRvXPImDcjhvcPfdAeyG0T
4TkFWksOTjW0G9pLNEVL+liUs872EKE2b8s/JPD1dtD7WWWxgTwjbPVQyA==
-----END PUBLIC KEY-----
`,
}

// playerKeyPEM holds the public keys for games by players that are listed after review, with numbers 501–750
// (docs/signing-keys.md).
var playerKeyPEM = map[uint32]string{
	501: `-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEHkGGxZVse1kmb715zqH3qzbba5X+
cPVlWbeynvl3J0OOMqfvzopSWMoyXnTf8bmE8NRpkdRqLlj+/4aaTur9cQ==
-----END PUBLIC KEY-----
`,
}

// personalKeyPEM holds the public keys for players' previews, with numbers from 1001 up (docs/signing-keys.md).
var personalKeyPEM = map[uint32]string{
	1001: `-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEIOdivbkFarazm4Yaujjb8A1NqdoR
fI//P9rVOhSyQ/fHHENLJbXHxzqGeMmz8BVg9uXDBmz94CSc7RMKJOEifw==
-----END PUBLIC KEY-----
`,
}

// PlatformKeys are the parsed platform public keys by number. The automatic updates of the online play nodes
// are also verified with them, so personal keys must not be added: what they sign is only previews that have
// not been reviewed.
var PlatformKeys = parseKeys("platform", platformKeyPEM)

// PlayerKeys are the parsed public keys for games by players, by number. They must not be added to PlatformKeys
// either: a reviewed game must not be able to pass as an update for a node or the system.
var PlayerKeys = parseKeys("player", playerKeyPEM)

// PersonalKeys are the parsed personal public keys by number (see docs/creators.md for how handhelds use them).
var PersonalKeys = parseKeys("personal", personalKeyPEM)

func parseKeys(kind string, pems map[uint32]string) map[uint32]*ecdsa.PublicKey {
	keys := map[uint32]*ecdsa.PublicKey{}
	for id, text := range pems {
		key, err := parsePublicKey([]byte(text))
		if err != nil {
			panic(fmt.Sprintf("%s key %d: %v", kind, id, err))
		}
		keys[id] = key
	}
	return keys
}

// SignaturePlaceholder is the content of the signature section written by gw pack.
func SignaturePlaceholder() []byte { return make([]byte, SignatureSize) }

// locateSignature finds the signature section. It must be the last entry in the section directory, and its data
// must be exactly the last SignatureSize bytes of the file. It returns the offsets of the directory entry and
// of the data in the file; found is false if there is no signature section.
func locateSignature(data []byte) (entry, offset int, found bool, err error) {
	le := binary.LittleEndian
	if len(data) < HeaderSize {
		return 0, 0, false, errors.New("not a .gwp file")
	}
	count, dir := int(le.Uint32(data[132:])), int(le.Uint32(data[136:]))
	if count == 0 || dir+count*SectionSize > len(data) {
		return 0, 0, false, errors.New("section directory is outside the file")
	}
	for i := 0; i < count; i++ {
		if le.Uint32(data[dir+i*SectionSize:]) == SectionSignature && i != count-1 {
			return 0, 0, false, errors.New("the signature section is not the last section")
		}
	}
	entry = dir + (count-1)*SectionSize
	if le.Uint32(data[entry:]) != SectionSignature {
		return 0, 0, false, nil
	}
	offset = int(le.Uint32(data[entry+8:]))
	if le.Uint32(data[entry+12:]) != SignatureSize || offset+SignatureSize != len(data) {
		return 0, 0, false, errors.New("the signature section is not the last 128 bytes of the file")
	}
	return entry, offset, true, nil
}

// signedDigest is the SHA-256 of the signed message. For a package with digests that is its head.
func signedDigest(data []byte, entry, offset int) ([32]byte, error) {
	if HasDigests(data) {
		l, err := readDigests(data)
		if err != nil {
			return [32]byte{}, err
		}
		return contentDigest(data, l), nil
	}
	h := sha256.New()
	h.Write(data[:entry+16])
	h.Write([]byte{0, 0, 0, 0})
	h.Write(data[entry+20 : offset])
	var sum [32]byte
	copy(sum[:], h.Sum(nil))
	return sum, nil
}

// Sign returns the signed package, with the signature section and its crc32 filled in. The cloud signs by the
// same rules (ECDSA P-256 in WebCrypto); this one is for tests and local tools.
func Sign(data []byte, key *ecdsa.PrivateKey, keyID uint32) ([]byte, error) {
	entry, offset, found, err := locateSignature(data)
	if err != nil {
		return nil, err
	}
	if !found {
		return nil, errors.New("the package has no signature section; rebuild it with this version of gw pack")
	}
	if key.Curve != elliptic.P256() {
		return nil, errors.New("the key must be ECDSA P-256")
	}
	digest, err := signedDigest(data, entry, offset)
	if err != nil {
		return nil, err
	}
	r, s, err := ecdsa.Sign(rand.Reader, key, digest[:])
	if err != nil {
		return nil, err
	}
	out := append([]byte(nil), data...)
	sig := out[offset:]
	clear(sig)
	le := binary.LittleEndian
	le.PutUint32(sig[0:], SigECDSAP256)
	le.PutUint32(sig[4:], keyID)
	r.FillBytes(sig[8:40])
	s.FillBytes(sig[40:72])
	if !HasDigests(data) {
		le.PutUint32(out[entry+16:], crc32.ChecksumIEEE(sig))
	}
	return out, nil
}

// Verify checks the signature of a package, with PlatformKeys if keys is nil. It returns the result and the
// number of the key used for signing.
func Verify(data []byte, keys map[uint32]*ecdsa.PublicKey) (SignatureStatus, uint32, error) {
	if keys == nil {
		keys = PlatformKeys
	}
	entry, offset, found, err := locateSignature(data)
	if err != nil {
		return SigInvalid, 0, err
	}
	if !found {
		return SigMissing, 0, nil
	}
	le := binary.LittleEndian
	sig := data[offset:]
	alg, keyID := le.Uint32(sig), le.Uint32(sig[4:])
	switch alg {
	case SigNone:
		return SigUnsigned, 0, nil
	case SigECDSAP256:
	default:
		return SigInvalid, keyID, fmt.Errorf("unknown signature algorithm %d", alg)
	}
	key, ok := keys[keyID]
	if k, any := keys[anyKeyID]; any {
		key, ok = k, true
	}
	if !ok {
		return SigUnknownKey, keyID, nil
	}
	digest, err := signedDigest(data, entry, offset)
	if err != nil {
		return SigInvalid, keyID, err
	}
	r, s := new(big.Int).SetBytes(sig[8:40]), new(big.Int).SetBytes(sig[40:72])
	if !ecdsa.Verify(key, digest[:], r, s) {
		return SigInvalid, keyID, errors.New("the signature does not match: the package was changed after it was signed")
	}
	if HasDigests(data) { // the signature covers the digests, and they cover the rest
		if bad, err := CheckDigests(data); err != nil || len(bad) != 0 {
			return SigInvalid, keyID, fmt.Errorf("%d blocks do not match their digests: the package was changed after it was signed", len(bad))
		}
	}
	return SigValid, keyID, nil
}
