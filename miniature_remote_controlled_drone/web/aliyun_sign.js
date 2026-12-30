/* 阿里云 IoT MQTT over WSS 登录参数计算（纯 JS HMAC-SHA1，不依赖 crypto.subtle，HTTP 页面也可用）。 */
(function (root) {
    'use strict';

    /** 转换字符串为 UTF-8 字节。 @param str 输入字符串 */
    function utf8Bytes(str) {
        return Array.from(new TextEncoder().encode(str));
    }

    /** 计算 SHA-1 摘要。 @param bytes 输入字节数组 */
    function sha1(bytes) {
        var msg = bytes.slice();
        var bitLen = bytes.length * 8;
        var hi = Math.floor(bitLen / 0x100000000);
        var lo = bitLen >>> 0;
        var h = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0];
        var w = new Array(80);
        var i, t, a, b, c, d, e, f, k, tmp, x;
        var out = [];

        msg.push(0x80);
        while (msg.length % 64 !== 56) {
            msg.push(0);
        }
        msg.push((hi >>> 24) & 255, (hi >>> 16) & 255, (hi >>> 8) & 255, hi & 255,
                 (lo >>> 24) & 255, (lo >>> 16) & 255, (lo >>> 8) & 255, lo & 255);

        for (i = 0; i < msg.length; i += 64) {
            for (t = 0; t < 16; t++) {
                w[t] = (msg[i + 4 * t] << 24) | (msg[i + 4 * t + 1] << 16) | (msg[i + 4 * t + 2] << 8) | msg[i + 4 * t + 3];
            }
            for (t = 16; t < 80; t++) {
                x = w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16];
                w[t] = (x << 1) | (x >>> 31);
            }
            a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4];
            for (t = 0; t < 80; t++) {
                if (t < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
                else if (t < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
                else if (t < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
                else { f = b ^ c ^ d; k = 0xca62c1d6; }
                tmp = (((a << 5) | (a >>> 27)) + f + e + k + w[t]) | 0;
                e = d; d = c; c = (b << 30) | (b >>> 2); b = a; a = tmp;
            }
            h[0] = (h[0] + a) | 0; h[1] = (h[1] + b) | 0; h[2] = (h[2] + c) | 0;
            h[3] = (h[3] + d) | 0; h[4] = (h[4] + e) | 0;
        }
        h.forEach(function (v) {
            out.push((v >>> 24) & 255, (v >>> 16) & 255, (v >>> 8) & 255, v & 255);
        });
        return out;
    }

    /** 将字节转换为十六进制字符串。 @param bytes 输入字节数组 */
    function toHex(bytes) {
        return bytes.map(function (b) { return (b < 16 ? '0' : '') + b.toString(16); }).join('');
    }

    /** 计算阿里云认证签名。 @param key 密钥 @param message 待签名内容 */
    function hmacSha1Hex(key, message) {
        var k = utf8Bytes(key);
        var ipad, opad;

        if (k.length > 64) {
            k = sha1(k);
        }
        while (k.length < 64) {
            k.push(0);
        }
        ipad = k.map(function (b) { return b ^ 0x36; });
        opad = k.map(function (b) { return b ^ 0x5c; });
        return toHex(sha1(opad.concat(sha1(ipad.concat(utf8Bytes(message))))));
    }

    /* cfg: {host, productKey, deviceName, deviceSecret, protocol: 'ws'|'wss'}；clientId/timestamp 为字符串。
       阿里云规定 wss 用 securemode=2，ws 用 securemode=3，两者都走 443 端口。 */
    function buildAliyunMqttAuth(cfg, clientId, timestamp) {
        var content = 'clientId' + clientId + 'deviceName' + cfg.deviceName + 'productKey' + cfg.productKey + 'timestamp' + timestamp;
        var secure = cfg.protocol !== 'ws';

        return {
            url: (secure ? 'wss://' : 'ws://') + cfg.host + ':443/mqtt',
            clientId: clientId + '|securemode=' + (secure ? '2' : '3') + ',signmethod=hmacsha1,timestamp=' + timestamp + '|',
            username: cfg.deviceName + '&' + cfg.productKey,
            password: hmacSha1Hex(cfg.deviceSecret, content)
        };
    }

    var api = { hmacSha1Hex: hmacSha1Hex, buildAliyunMqttAuth: buildAliyunMqttAuth };

    if (typeof module !== 'undefined' && module.exports) {
        module.exports = api;
    } else {
        root.AliyunSign = api;
    }
})(this);
