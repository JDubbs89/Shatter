import Foundation
import CryptoKit

// Shared by the playback app and ReplayKit extension. See crypto.hpp.
@_cdecl("shatter_crypto")
public func shatterCrypto(_ operation: Int32, _ key: UnsafeRawPointer, _ keySize: Int32,
                          _ iv: UnsafeRawPointer, _ ivSize: Int32,
                          _ input: UnsafeRawPointer, _ inputSize: Int32,
                          _ output: UnsafeMutableRawPointer, _ capacity: Int32) -> Int32 {
    let secret = Data(bytes: key, count: Int(keySize))
    let bytes = Data(bytes: input, count: Int(inputSize))
    let result: Data
    do {
        switch operation {
        case 0:
            let pair = P256.KeyAgreement.PrivateKey()
            result = pair.publicKey.x963Representation + pair.rawRepresentation
        case 1:
            let local = try P256.KeyAgreement.PrivateKey(rawRepresentation: secret)
            let remote = try P256.KeyAgreement.PublicKey(x963Representation: bytes)
            let shared = try local.sharedSecretFromKeyAgreement(with: remote)
            result = shared.withUnsafeBytes { Data($0) }
        case 2, 3:
            let nonce = try AES.GCM.Nonce(data: Data(bytes: iv, count: Int(ivSize)))
            let symmetric = SymmetricKey(data: secret)
            if operation == 2 {
                let box = try AES.GCM.seal(bytes, using: symmetric, nonce: nonce)
                result = box.ciphertext + box.tag
            } else {
                let box = try AES.GCM.SealedBox(nonce: nonce, ciphertext: bytes.dropLast(16),
                                               tag: bytes.suffix(16))
                result = try AES.GCM.open(box, using: symmetric)
            }
        default: return 0
        }
    } catch { return 0 }
    guard result.count <= Int(capacity) else { return 0 }
    result.copyBytes(to: output.assumingMemoryBound(to: UInt8.self), count: result.count)
    return Int32(result.count)
}
