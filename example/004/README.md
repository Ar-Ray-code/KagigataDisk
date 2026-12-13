# example/004: 耐量子計算機暗号（PQC）対応 FIDO2 USBセキュリティキーとベンチマーク

ファームウェア `kagigatadisk_pqc_bench`（`kagigatadisk_pqc_bench/`）は、[example/002](../002/README.md) の `kagigatadisk_fido` と同じようにFIDO2キーとして使え、PQC署名のベンチマークもキーの上で実行できます。

[example/002](../002/README.md) のFIDO2キーに、耐量子計算機暗号の署名 **ML-DSA**（NIST FIPS 204）と、ML-DSAとECDSA P-256を組み合わせた **ハイブリッド（composite）署名** を加えたサンプルです。従来のES256（`-7`）もそのまま使えるので、いまのWebサービス・ブラウザでも002と同じように動きます。

準備（ツールと `./tools/install.sh`）はリポジトリの [README](../../README.md) を見てください。

## 書き込み

> [!WARNING]
> 書き込むと、キーに登録済みのパスキーとPINはすべて消えます。

```bash
./tools/kagigata_flash.sh 004 --build
```

LEDの意味、タッチのしかた、USB ID（002と同じ `cafe:4004`）、`-D` で指定する設定は002と同じです。004では次の設定も使えます。

| 変数 | 既定値 | 内容 |
|---|---|---|
| `KGFIDO_COMPOSITE` | `ON` | ハイブリッド（ML-DSA + ES256）を入れるか |
| `KGFIDO_COSE_MLDSA44_ES256` / `KGFIDO_COSE_MLDSA65_ES256` | `-54` / `-55` | ハイブリッドのCOSE値（仮、下記） |
| `KGFIDO_TOUCH_MIN_DELTA` / `KGFIDO_TOUCH_PCT` | `20` / `20` | タッチの感度。読み値が未接触時より max(この値, この割合) を超えて増えたらタッチ。小さいほど敏感（002は `40` / `30`） |

タッチが反応しにくいときは `./tools/kgfido.py touch --watch` で触れたときの増え方を見て、感度を調整してください。

## 使い方と動作確認

ふだんの使い方は002と同じです（サイトでパスキーを登録・ログインし、LED1が点滅したらカード端子に触れる）。PQCのパスキーは、サイト（RP）が `pubKeyCredParams` でML-DSAを要求したときだけ作られます。ブラウザ側の対応はまだ過渡期なので、PCから直接確かめるツールを用意しています。

```bash
./tools/kgfido.py info        # 状態と対応アルゴリズム（getInfo の algorithms）
./tools/kgfido.py selftest    # 全アルゴリズムの鍵生成・署名・検証。タッチ不要
./tools/kgfido.py test        # アルゴリズムごとに登録 → 認証 → PCで署名を検証（タッチ5回）
./tools/kgfido.py test --alg mldsa65 --rk --full   # 一部だけ、常駐クレデンシャル、追加の確認つき
./tools/kgfido.py bench       # ベンチマーク（後述）。タッチ不要
```

- `selftest` はキーの秘密を使わず、公開の固定テスト鍵で署名します。処理時間とRAMの使用量（スタック・作業領域）も表示します。
- `test` は `getInfo`（`maxMsgSize` と `algorithms`）、`makeCredential`（packed自己アテステーションの検証）、`getAssertion`（署名とカウンタの検証）を順に確認します。`getAssertion` は既定でタッチなし（`up=false`）です。`--rk` を付けると常駐クレデンシャルとして保存し、そのぶんキーの枠（32件）を使います。
- 署名の検証には `openssl` コマンドを使います。ML-DSAの検証にはOpenSSL 3.5以降が必要です（なければ `liboqs-python` を使います）。

### ベンチマーク

```bash
./tools/kgfido.py bench                         # 全アルゴリズム、各100回
./tools/kgfido.py bench --alg mldsa65 -n 400 --hist --csv mldsa65.csv
```

キーの上で「鍵の生成 → 署名 → 検証」を指定の回数くり返し、キー自身のタイマー（μs）で測った時間の中央値・平均・最小・95パーセンタイル・最大・標準偏差、1秒あたりの回数、CPUサイクル数（150 MHz換算）を表示します。USBの通信時間は含みません。

- 回ごとに別の公開テスト鍵と別のメッセージを使います（`selftest` と同じく、キーの秘密は使いません）。署名するメッセージは既定で69 B（WebAuthnの `authenticatorData` 37 B + `clientDataHash` 32 B）で、`--msg-len` で変えられます（最大1,024 B）。
- `sign` には、ML-DSAの秘密鍵を32 Bのシードから展開する時間（`expand`）が含まれます。ファームウェアは署名のたびにこれを行うので、実際の `getAssertion` に近い値です。
- ML-DSAの署名は、条件を満たす署名が出るまでやり直す方式（rejection sampling）のため、時間が回ごとに大きくばらつきます。`attempts` はその平均と最大の回数で、平均は理論値（ML-DSA-44で4.25、65で5.1）に近づきます。`--hist` で回数の分布も表示します。
- `--csv FILE` で全回の生データ（`keygen_us, expand_us, sign_us, verify_us, attempts, verified`）を保存します。
- 途中でCtrl-Cを押すと、キーにCANCELを送ってそこまでの結果を表示します。
- `--sim` でホストシミュレータに対しても実行できます（PCでの時間になります）。

### キーなしで確認する（ホストシミュレータ）

ファームウェアと同じ `ctap2.c`・`credalg.c`・`pqc.c`・`store.c` をPC上でビルドし、同じテストを流せます。タッチは常に成功する扱いで、CANCELの動作もここで確かめます。

```bash
make -C example/004/kagigatadisk_pqc_bench/test/host test        # ビルドとCBORの単体テスト
./tools/kgfido.py --sim example/004/kagigatadisk_pqc_bench/test/host/build/kgfido_sim test
```

## 対応アルゴリズム

| 名前 | COSE alg | 公開鍵 | 署名 | 規格 |
|---|---|---|---|---|
| ES256 | `-7` | 64 B（EC2） | ≤ 72 B | 002と同じ |
| ML-DSA-44 | `-48` | 1,312 B（AKP） | 2,420 B | FIPS 204, RFC 9964（IANA登録済み） |
| ML-DSA-65 | `-49` | 1,952 B（AKP） | 3,309 B | FIPS 204, RFC 9964（IANA登録済み） |
| ML-DSA-44-ES256 | `-54`（仮） | 1,377 B（AKP） | ≤ 2,492 B | RFC 10073 |
| ML-DSA-65-ES256 | `-55`（仮） | 2,017 B（AKP） | ≤ 3,381 B | RFC 10073 |

- ML-DSAはRFC 9964のとおり、鍵型AKP（`kty` 7、公開鍵は `-1`）で表し、空のcontext文字列で署名します。
- ハイブリッドはRFC 10073（Composite ML-DSA）の構成です。`M' = "CompositeAlgorithmSignatures2025" || Label || 0x00 || PH(M)` を、ML-DSA（context = Label）とECDSA P-256（SHA-256）の両方で署名し、署名は `ML-DSA署名 || DER ECDSA署名`、公開鍵は `ML-DSA公開鍵 || 04|x|y` です。PHはML-DSA-44版がSHA-256、65版がSHA-512です。
- **ハイブリッドのCOSE値はまだIANAに登録されていません。** `-54` / `-55` はdraft-ietf-jose-pq-composite-sigs-07がIANAに要求している値です。登録値が変わったら `-DKGFIDO_COSE_MLDSA44_ES256=...` / `-DKGFIDO_COSE_MLDSA65_ES256=...` で変更でき、`-DKGFIDO_COMPOSITE=OFF` で外せます（`tools/kgfido.py` 側は同名の環境変数で合わせます）。
- アテステーションはpacked形式です。自己アテステーションでは新しいクレデンシャル自身の鍵とアルゴリズムで署名します。`KGFIDO_ATTEST_KEY` を指定したバッチアテステーションでは、従来どおりES256で署名します。

## 実測値（RP2354A、150 MHz）

`./tools/kgfido.py bench -n 100` の結果です（単位はms、中央値 / 平均。メッセージ69 B）。

| | 鍵の生成 | 署名 | （うち秘密鍵の展開） | 検証 | 署名のやり直し回数（平均 / 最大） |
|---|---|---|---|---|---|
| ES256 | 34.2 | 42.4 / 42.4 | – | 147.0 | – |
| ML-DSA-44 | 17.9 | 103 / 118（最大487） | 17.5 | 17.7 | 4.45 / 22 |
| ML-DSA-65 | 29.7 | 166 / 227（最大998） | 29.3 | 29.2 | 5.58 / 29 |
| ML-DSA-44-ES256 | 52.5 | 131 / 152（最大385） | 17.7 | 165.7 | 4.00 / 15 |
| ML-DSA-65-ES256 | 64.3 | 216 / 281（最大1,272） | 29.5 | 177.5 | 5.86 / 35 |

- ML-DSAの検証はES256の検証より5〜8倍速く、署名は1回あたりのやり直しのため平均ではES256より遅くなります。ML-DSA-65でも、まれな最悪の場合で約1秒です（その間も100 msごとに `KEEPALIVE` を送ります）。
- ES256の検証は、署名の生成より遅くなります（Mbed TLSの楕円曲線の計算による）。キー上で検証するのはselftestとbenchだけで、FIDO2の動作では検証しません。
- スタックの最大使用量は4.7 KB（32 KB中）、ML-DSAの作業領域は11.5 KB（13 KB中）です。
- ML-DSA-65の `makeCredential` の応答は約5.4 KB（CTAPHIDで92パケット）です。
- `./tools/kgfido.py test` では、5つのアルゴリズムすべてで登録（自己アテステーション）と認証の署名をPCで検証でき、ML-DSAの署名中に `KEEPALIVE(PROCESSING)` が届くことも確認しています。
- ファームウェアの大きさはflash約119 KB（2 MB中。002は約80 KB）、静的RAM約90 KB（520 KB中）です。

## 設計メモ

### 暗号ライブラリ

[mldsa-native](https://github.com/pq-code-package/mldsa-native) v2.1.0（`third_party/mldsa-native`、Apache-2.0/ISC/MIT）を使っています。PQCleanのリファレンス実装を元にしたもので、CBMCとHOL-Lightで検証されており、組み込み向けの次の設定があることから選びました。

- `MLD_CONFIG_REDUCE_RAM`: 行列Aを署名中に1行ずつ展開し、ML-DSA-65の署名に要るRAMを約68 KBから約12 KBに減らす
- `MLD_CONFIG_CUSTOM_ALLOC_FREE`: 大きな一時領域をスタックでなく固定の作業領域（`pqc.c` のアリーナ）から取り、最大使用量を測れるようにする
- `MLD_CONFIG_SIGN_HOOK_ATTEMPT`: 署名の再試行ごとに呼ばれるフック。ここでKEEPALIVEを送り、CANCELで中断する

pqm4のCortex-M4向けアセンブリはより速いものの、ビルドが複雑になるため、移植しやすいC実装を優先しました。ML-DSA-44と65を1つのファームウェアに入れています（`src/mldsa_build.c`）。乱数はRP2350のTRNGで種を入れたCTR-DRBG（002と同じ）から取り、署名はFIPS 204のhedged方式（毎回32 Bの乱数 `rnd` を混ぜる）です。

### 鍵の保存（シードからの展開）

秘密鍵はどのアルゴリズムでもflashに保存しません。クレデンシャルIDに入れた鍵種別とnonceから、マスターシークレット由来の鍵で毎回導出します（`src/credalg.h`）。

```
credential ID (50 B) = 0x02 | 種別 | nonce (32) | LEFT(HMAC(mac_key, 0x02|種別|nonce|rpIdHash), 16)
ECDSAの秘密鍵     = HMAC(seed_key, rpIdHash | nonce | 種別 | i)   i = 0..7 で最初に有効なもの
ML-DSAのシード ξ  = HMAC(seed_key, rpIdHash | nonce | 種別 | 0x80)
```

ML-DSAの秘密鍵（2.5〜4 KB）は、署名のたびに32 Bのシード ξ からRAM上で展開し（FIPS 204 ML-DSA.KeyGen_internal）、使い終わったら消去します。そのため、PQCのクレデンシャルもES256と同じく、常駐クレデンシャルの1セクタ（512 B）しかflashを使いません。常駐クレデンシャルの構造体にはバージョン（`STORE_RK_VERSION`）とアルゴリズム（COSE値）を持たせ、種類の違うクレデンシャルを混在して保存できます。002のストアとは形式が違うため、002から書き換えると最初の起動でストアを初期化します。

### バッファとプロトコル

- CTAPHIDの送受信バッファと `maxMsgSize` は7,609 B（初期パケット57 B + 継続パケット59 B × 128、CTAPHIDで送れる最大）です。ML-DSA-65のhybrid自己アテステーションの応答（約5.5 KB）も収まります。
- `makeCredential` は `pubKeyCredParams` のうち、対応している最初のアルゴリズム（RPの優先順）を選びます。`getInfo` は `algorithms`（0x0A）で対応アルゴリズムを返します。
- ML-DSAの署名中は100 msごとに `KEEPALIVE(PROCESSING)` を送り、他のチャネルには `CHANNEL_BUSY` を返します。CANCELを受けると署名を中断し、常駐クレデンシャルは保存しません。
- CBORの長いバイト列（`0x59` の2バイト長）は既存の実装で問題なく扱えることを単体テスト（`test/host/cbor_test.c`）で確認しています。

### メモリ

pico-sdkの既定のスタックは4 KB（SCRATCH_Y）で、ML-DSAとMbed TLSを合わせると足りません（実測4.4 KB）。`main()` は最初にRAM上の32 KBのスタックに移り、Cortex-M33の `MSPLIM` をその底に設定します（溢れたら上書きせずフォールトで止まる）。スタックは決まった値で埋めておき、どこまで使われたかを `info`・`selftest`・`bench` で表示します。

## 注意事項

- 002の注意事項はすべて当てはまります（サンプルであること、秘密をflashに平文で保存していること、FIDO Allianceの認定を受けていないこと、USB IDのこと）。
- PQCのパスキーを使えるかはブラウザ・OS・サイトの対応次第です。また、応答が2 KBを超えるため、受け取れる応答の大きさに上限があるクライアント（libfido2を使うものなど）ではML-DSAの登録・認証が失敗することがあります。ES256のパスキーには影響しません。
- ハイブリッドのCOSE値は仮の値です（上記）。
