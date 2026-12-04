# example/003: 4chタッチセンサー + チューニングGUI

KagigataDiskのカード端子（GPIO0/1/2/7）を、**4つの独立した静電容量タッチセンサー**にするサンプルです。002のタッチ検出（端子をLowにして離し、プルアップでHighに戻るまでの時間を数える）を踏襲し、4つを別々のしきい値で判定します。

PC用のGUI（Rust製）で、感度・タッチ時間などの詳細を見ながら、デバイスの設定をその場で調整できます。

準備（ツールと `./tools/install.sh`）はリポジトリの [README](../../README.md) を見てください。**003を初めて使うときは `./tools/install.sh` をもう一度実行**してください（003用のudevルールが増えました）。

## 書き込み


```bash
./tools/kagigata_flash.sh 003 --build
```

- 002が書かれているときだけ、LED1〜3が全点灯したらカード端子に**3秒間触れ続けて**ください。
- `flashed 003` と出れば完了です。003が動いているときは、触れずに書き込めます。

## GUI

```bash
cd example/003/gui
cargo run --release
```

PCのUSBに挿すと自動で接続します（Linux。hidrawを直接使うので追加ドライバは不要）。

| 場所 | 内容 |
|---|---|
| チャンネル4枚 | タッチ状態、raw / base / delta / threshold、タッチ回数、長押し回数、直近・最長・平均のタッチ時間、ピーク値、ノイズσとSNR |
| グラフ | 4chの波形（delta / raw 切り替え）。選んだchのしきい値・解除レベル・基準値も表示。一時停止して拡大できる |
| 右パネル | チャンネルごとの調整（下表）。「全chまとめて編集」も可 |
| ログ | タッチの押下・長押し（LONG）・解除と時間。CSVに書き出せる |

### 調整できる項目

| 項目 | 内容 |
|---|---|
| touch threshold (%) / minimum threshold | 基準値からどれだけ増えたらタッチとみなすか（%と最小カウントの大きい方） |
| release level (%) | しきい値に対する解除レベル（ヒステリシス） |
| debounce touch / release | 連続して何サンプルで確定するか |
| drift tracking | 温度・湿度による基準値のゆっくりした変化への追従速度 |
| long press after | この時間タッチし続けると長押しと判定（1回のタッチにつきイベントを1回）。0で無効 |
| stuck timeout | これより長いタッチは「物が載っている」とみなして基準値を取り直す |
| sampling period | 測定周期（1〜100 ms） |
| charge cycles | 1回の測定で足し合わせる充電回数（多いほど細かく低ノイズ、遅くなる） |

変更はすぐデバイスに反映されます。**Save to device** を押すと、フラッシュに保存して抜き差ししても残ります（●は未保存の印）。

チューニングの目安：触れていないときの `noise σ` よりしきい値が十分大きく、触れたときの `peak` が `thr` を余裕で超える（SNR 10以上）ようにします。

## LED

| LED | 意味 |
|---|---|
| LED1 | どれかのchがタッチ中 |
| LED2 | GUIとの通信 |
| LED3 | 1 Hzの点滅（動作中） |

## 他のファームウェアに戻す

GUIの **Flash other firmware...** を押すとUF2ブートローダー（`RP2350` ドライブ）に入ります。GUIが使えないときは `./tools/boot0.sh` でも同じです。そのあと戻したいサンプルを書き込みます。

```bash
./tools/kagigata_flash.sh 001 --build   # USBドライブ
./tools/kagigata_flash.sh 002 --build   # FIDOキー
```

003のチューニングはフラッシュの最後の4 KiBに残り、002は未知のデータとして無視します（002のパスキーを置く領域には、003の設定が重なっても壊れません）。

## ビルド変数

`./tools/kagigata_flash.sh 003 -DKGTOUCH_GPIOS=...` のように `-D` で指定します（次回以降も使われます）。

| 変数 | 既定値 | 内容 |
|---|---|---|
| `KGTOUCH_GPIOS` | `0,1,2,7` | ch0〜3のGPIO（LEDの12/14/19は不可） |
| `KGTOUCH_USB_VID` / `KGTOUCH_USB_PID` | `0xCAFE` / `0x4005` | USB ID（TinyUSBのサンプルのVID。変えたら `tools/env.sh`・udevルール・GUIの `proto.rs` も合わせる） |
| `KGTOUCH_MANUFACTURER` / `KGTOUCH_PRODUCT` | `TinyUSB` / `KagigataDisk Touch` | USBの名前 |

## 仕様

- USBはベンダー定義HID 1つ（64バイトのレポート、report IDなし）。プロトコルは [`proto.h`](kagigatadisk_touch/src/proto.h) と [`gui/src/proto.rs`](gui/src/proto.rs)。
- 測定は全chを `sampling period` ごとに順に行い、ストリームでGUIへ送ります。タッチの押下・長押し到達・解除はイベントとして別に送るので、GUIが取りこぼしても統計は正確です。
