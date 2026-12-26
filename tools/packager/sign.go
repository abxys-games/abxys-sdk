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

// 平台签名（格式见 sdk/include/gw/gwp.h 的 gwp_signature）：gw pack 在包的最后写一个未签名的占位段，
// 平台发布时就地填写这一段和它在段目录里的 crc32，包的其余字节不变。
// 签名的消息是从文件开头到签名段数据之前的全部字节，其中签名段目录条目的 crc32 按 0 计。

const (
	SignatureSize = 128
	// SigNone 是未签名的占位；SigECDSAP256 是 ECDSA P-256，摘要用 SHA-256，r 和 s 各 32 字节大端。
	SigNone      = 0
	SigECDSAP256 = 1
)

// SignatureStatus 是验签的结果。
type SignatureStatus string

const (
	SigMissing    SignatureStatus = "missing"     // 没有签名段：旧版 gw 打的包
	SigUnsigned   SignatureStatus = "unsigned"    // 有占位段，没有签名：本地 gw pack 打的包
	SigValid      SignatureStatus = "valid"       // 用已知的平台密钥验证通过
	SigPlayer     SignatureStatus = "player"      // 用玩家作品的密钥验证通过：玩家做的，审核后上架的（gw inspect 用）
	SigPersonal   SignatureStatus = "personal"    // 用已知的个人密钥验证通过：玩家自己的预览，没有审核过（gw inspect 用）
	SigUnknownKey SignatureStatus = "unknown_key" // 签了名，但不是已知的平台密钥
	SigInvalid    SignatureStatus = "invalid"     // 签名不对：包被改过，或者签名段的位置不对
)

// anyKeyID 是 AnyKeyID 返回的表里唯一的键：表示“不管签名写的是哪个编号，都用这把钥匙验”。
const anyKeyID = ^uint32(0)

// AnyKeyID 返回一张只有 key 的公钥表，验签时不看签名里的密钥编号。gw inspect --key 用它。
func AnyKeyID(key *ecdsa.PublicKey) map[uint32]*ecdsa.PublicKey {
	return map[uint32]*ecdsa.PublicKey{anyKeyID: key}
}

// ReadPublicKey 读 PEM 格式的 ECDSA P-256 公钥（SubjectPublicKeyInfo）。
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

// ParsePublicKey 读 PEM 格式的 P-256 公钥（平台公钥的格式）。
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

// platformKeyPEM 是 ABXYS 的平台公钥（PEM），按编号：在用的和备用的。私钥只在签名服务里（docs/signing-keys.md）。
// 在后台生成新的备用以后加进来，和 modules/store/keys.c 一起改。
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

// playerKeyPEM 是给审核上架的玩家作品签名的公钥，编号 501–750（docs/signing-keys.md）。
var playerKeyPEM = map[uint32]string{
	501: `-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEHkGGxZVse1kmb715zqH3qzbba5X+
cPVlWbeynvl3J0OOMqfvzopSWMoyXnTf8bmE8NRpkdRqLlj+/4aaTur9cQ==
-----END PUBLIC KEY-----
`,
}

// personalKeyPEM 是给玩家的预览签名的公钥，编号从 1001 起（docs/signing-keys.md）。
var personalKeyPEM = map[uint32]string{
	1001: `-----BEGIN PUBLIC KEY-----
MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEIOdivbkFarazm4Yaujjb8A1NqdoR
fI//P9rVOhSyQ/fHHENLJbXHxzqGeMmz8BVg9uXDBmz94CSc7RMKJOEifw==
-----END PUBLIC KEY-----
`,
}

// PlatformKeys 是解析好的平台公钥，按编号。对战节点的自动更新也用它验签，所以个人公钥不能放进来：
// 用个人密钥签的只是没审核过的预览。
var PlatformKeys = parseKeys("platform", platformKeyPEM)

// PlayerKeys 是解析好的给玩家作品签名的公钥，按编号。也不能放进 PlatformKeys：审核过的游戏不能冒充节点和系统的更新。
var PlayerKeys = parseKeys("player", playerKeyPEM)

// PersonalKeys 是解析好的个人公钥，按编号（掌机端怎么用它见 docs/creators.md 的“预发布”）。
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

// SignaturePlaceholder 是 gw pack 写的签名段内容。
func SignaturePlaceholder() []byte { return make([]byte, SignatureSize) }

// locateSignature 找到签名段：它必须是段目录的最后一条，数据正好是文件的最后 SignatureSize 字节。
// 返回目录条目和数据在文件中的偏移；没有签名段时 found 为 false。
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

// signedDigest 是签名消息的 SHA-256。
func signedDigest(data []byte, entry, offset int) [32]byte {
	h := sha256.New()
	h.Write(data[:entry+16])
	h.Write([]byte{0, 0, 0, 0})
	h.Write(data[entry+20 : offset])
	var sum [32]byte
	copy(sum[:], h.Sum(nil))
	return sum
}

// Sign 返回签了名的包：填写签名段和它的 crc32。云端用同样的规则签名（WebCrypto 的 ECDSA P-256），这里给测试和本地工具用。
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
	digest := signedDigest(data, entry, offset)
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
	le.PutUint32(out[entry+16:], crc32.ChecksumIEEE(sig))
	return out, nil
}

// Verify 检查包的签名，keys 为 nil 时用 PlatformKeys。返回结果和签名用的密钥编号。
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
	digest := signedDigest(data, entry, offset)
	r, s := new(big.Int).SetBytes(sig[8:40]), new(big.Int).SetBytes(sig[40:72])
	if !ecdsa.Verify(key, digest[:], r, s) {
		return SigInvalid, keyID, errors.New("the signature does not match: the package was changed after it was signed")
	}
	return SigValid, keyID, nil
}
