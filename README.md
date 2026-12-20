# DX12 Toon Shading

DirectX 12 で実装したトゥーンシェーディング(セルシェーディング)のサンプルです。
外部ライブラリを一切使わず、Windows SDK だけでビルドできます。

解説記事: [DirectX 12でトゥーンシェーディング（セルシェーディング＋輪郭線）を実装する](https://massie0414.com/index.php/game_production/directx/directx12/18441/)

![screenshot](docs/screenshot.png)

## 特徴

| 手法 | 内容 | 実装 |
| --- | --- | --- |
| 陰影の段階化 | Half-Lambert の明るさを N 段階に量子化し、明部色と暗部色を補間 | `ToonPS.hlsl` |
| 二値ハイライト | Blinn-Phong の鏡面反射をしきい値で 0/1 に切り替え | `ToonPS.hlsl` |
| リムライト | 視線と法線がなす角が大きい(輪郭付近)部分を明るくする | `ToonPS.hlsl` |
| 輪郭線 | 背面法(Inverted Hull):法線方向に押し出したメッシュを表面カリングで描画 | `OutlineVS.hlsl` / `OutlinePS.hlsl` |

工夫している点:

- **段差のアンチエイリアス** — 量子化やしきい値の境界を `fwidth()` で 1px 程度だけ補間し、ジャギーを抑えています。
- **画面上で一定幅の輪郭線** — 押し出しをクリップ空間で行い、カメラとの距離に関係なく指定したピクセル幅になるようにしています。
- **輪郭線の割れ対策** — 立方体のように面ごとに法線が分かれるメッシュでも輪郭が途切れないよう、頂点に平滑化法線(`smoothNormal`)を別途持たせて押し出しに使っています。
- **シェーダーはビルド時にコンパイル** — Visual Studio の HLSL コンパイラ(FXC)でヘッダーファイルに埋め込むため、実行時にシェーダーファイルは不要です。

## 動作環境

- Windows 10 / 11 (x64)
- DirectX 12 対応 GPU(非対応の場合は WARP ソフトウェアレンダラーで動作)
- **Visual Studio 2026**(プラットフォームツールセット v145)
  - ワークロード「C++ によるデスクトップ開発」
  - Windows 10/11 SDK

## ビルド方法

### Visual Studio から

1. `DX12_ToonShading.sln` を Visual Studio 2026 で開く
2. 構成(`Debug` / `Release`)と プラットフォーム `x64` を選択
3. **F5** でビルドして実行

### コマンドラインから

「Developer PowerShell for VS 2026」で次を実行します。

```powershell
msbuild DX12_ToonShading.sln -p:Configuration=Release -p:Platform=x64
```

実行ファイルは `bin\x64\<構成>\ToonShading.exe` に出力されます。

> Debug ビルドでは D3D12 デバッグレイヤーを有効にします。Windows の「グラフィックス ツール」(オプション機能)がインストールされていない場合は自動的にスキップされます。

## 操作方法

| 入力 | 動作 |
| --- | --- |
| 左ドラッグ | カメラを回転 |
| マウスホイール | ズーム |
| ↑ / ↓ | 陰影の段階数を増減(2〜8) |
| ← / → | 輪郭線の太さを増減 |
| O | 輪郭線の ON / OFF |
| Space | アニメーションの一時停止 / 再開 |
| Esc | 終了 |

現在の設定はウィンドウのタイトルバーに表示されます。

## ファイル構成

```
DX12_ToonShading.sln            ソリューション (Visual Studio 2026)
ToonShading/
├── ToonShading.vcxproj         プロジェクト
├── src/
│   ├── main.cpp                ウィンドウ・D3D12 初期化・描画ループ
│   ├── Mesh.h / Mesh.cpp       球・トーラス・立方体・平面の手続き生成
└── shaders/
    ├── Common.hlsli            定数バッファ・頂点構造体の共通定義
    ├── ToonVS.hlsl / ToonPS.hlsl       トゥーンシェーディング本体
    └── OutlineVS.hlsl / OutlinePS.hlsl 輪郭線 (背面法)
docs/screenshot.png             スクリーンショット
```

## 描画の流れ

1 フレームは次の 2 パスで描画します。

1. **トゥーンパス**(裏面カリング)— すべてのオブジェクトを `ToonVS` / `ToonPS` で描画
2. **輪郭線パス**(表面カリング)— 地面以外のオブジェクトを `OutlineVS` で押し出し、`OutlinePS` で単色に塗る。
   押し出したメッシュの裏面のうち、元のメッシュからはみ出した部分だけが深度テストを通過して輪郭線になります。

定数バッファは 256 バイト境界のスロットに分けたアップロードヒープを常時マップして使い、
ルートシグネチャはルート CBV 2 つ(`b0` = シーン定数、`b1` = オブジェクト定数)だけのシンプルな構成です。
フレームバッファはダブルバッファリングで、フレームごとのコマンドアロケーターとフェンスで CPU/GPU を同期しています。

## カスタマイズ

- ライト色・輪郭線の色・ハイライトやリムのしきい値: `main.cpp` の `UpdateConstants()`
- オブジェクトの色や配置: `main.cpp` の `CreateScene()`
- 陰影の計算式: `shaders/ToonPS.hlsl`
