package org.shatter.link;

import java.math.BigInteger;
import java.security.*;
import java.security.interfaces.ECPublicKey;
import java.security.spec.*;
import java.util.Arrays;
import javax.crypto.*;
import javax.crypto.spec.*;

final class LinkCrypto {
    private static void coordinate(byte[] result, int offset, BigInteger value) {
        byte[] encoded = value.toByteArray();
        int n = Math.min(32, encoded.length);
        System.arraycopy(encoded, encoded.length-n, result, offset+32-n, n);
    }

    // Operation numbers match companions/crypto.hpp.
    static byte[] apply(int op, byte[] key, byte[] iv, byte[] input) throws GeneralSecurityException {
        if (op == 0) {
            KeyPairGenerator generator = KeyPairGenerator.getInstance("EC");
            generator.initialize(new ECGenParameterSpec("secp256r1"));
            KeyPair pair = generator.generateKeyPair();
            ECPoint point = ((ECPublicKey)pair.getPublic()).getW();
            byte[] secret = pair.getPrivate().getEncoded();
            byte[] result = new byte[65+secret.length];
            result[0] = 4;
            coordinate(result, 1, point.getAffineX());
            coordinate(result, 33, point.getAffineY());
            System.arraycopy(secret, 0, result, 65, secret.length);
            return result;
        }
        if (op == 1) {
            KeyFactory factory = KeyFactory.getInstance("EC");
            var local = (java.security.interfaces.ECPrivateKey)factory.generatePrivate(new PKCS8EncodedKeySpec(key));
            ECPoint remote = new ECPoint(new BigInteger(1, Arrays.copyOfRange(input,1,33)),
                                         new BigInteger(1, Arrays.copyOfRange(input,33,65)));
            KeyAgreement exchange = KeyAgreement.getInstance("ECDH");
            exchange.init(local);
            exchange.doPhase(factory.generatePublic(new ECPublicKeySpec(remote,local.getParams())),true);
            return exchange.generateSecret();
        }
        Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(op == 2 ? Cipher.ENCRYPT_MODE : Cipher.DECRYPT_MODE,
                    new SecretKeySpec(key,"AES"), new GCMParameterSpec(128,iv));
        return cipher.doFinal(input);
    }
}
