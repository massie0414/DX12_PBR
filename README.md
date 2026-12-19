# DX12_PBR

DirectX 12 で実装した **物理ベースレンダリング (PBR)** のサンプルプログラムです。
メタリック / ラフネスワークフローの Cook-Torrance BRDF を使い、7×7 個の球でメタリック値とラフネス値の変化による見た目の違いを確認できます。

## 特徴

- **DirectX 12** を直接使用 (外部ライブラリ不要。d3dx12.h も不使用)
- **Cook-Torrance マイクロファセット BRDF**
  - 法線分布関数 : GGX / Trowbridge-Reitz
  - 幾何減衰項 : Smith + Schlick-GGX
  - フレネル項 : Schlick 近似
  - エネルギー保存 (金属は拡散反射なし、`kD = (1 - F) * (1 - metallic)`)
- **ライト**
  - 平行光源 (太陽) × 1
  - 逆二乗減衰の点光源 × 4 (アニメーション、位置を発光球で表示)
- **環境光 (IBL の近似)**
  - 手続き的な空から拡散放射照度と、粗さに応じてぼかした鏡面反射を計算
  - 事前積分 BRDF は Karis の解析近似 (`EnvBRDFApprox`) を使用
- **HDR → LDR** : ACES Filmic トーンマッピング + sRGB レンダーターゲットによるガンマ補正
- HLSL はビルド時に FXC (Shader Model 5.1) でコンパイルされ、ヘッダーとして実行ファイルに埋め込まれます (実行時にシェーダーファイル不要)
- ウィンドウのリサイズ、最小化、High DPI に対応

## 画面構成

| 軸 | パラメーター |
| --- | --- |
| 横 (左 → 右) | ラフネス 0.0 → 1.0 |
| 縦 (下 → 上) | メタリック 0.0 → 1.0 |

背景には手続き的に生成した空と太陽を描画しています。

## 動作環境

- Windows 10 / 11 (x64)
- DirectX 12 対応 GPU (Feature Level 11_0 以上。見つからない場合は WARP にフォールバック)
- **Visual Studio 2026** (プラットフォームツールセット v145)
  - ワークロード「C++ によるデスクトップ開発」
  - Windows 10/11 SDK (10.0.22621.0 以降を推奨)

## ビルド方法

### Visual Studio から

1. `DX12_PBR.sln` を Visual Studio 2026 で開きます。
2. 構成 (`Debug` / `Release`) とプラットフォーム `x64` を選択します。
3. **ビルド → ソリューションのビルド** (`Ctrl+Shift+B`) を実行します。
4. `F5` で実行します。

### コマンドラインから

「Developer PowerShell for VS 2026」で以下を実行します。

```powershell
msbuild DX12_PBR.sln -p:Configuration=Release -p:Platform=x64
```

実行ファイルは `bin\x64\<構成>\DX12_PBR.exe` に出力されます。

> Debug ビルドでは D3D12 デバッグレイヤーを有効にします。デバッグレイヤーのメッセージを表示するには、Windows の「オプション機能」から **グラフィックス ツール** をインストールしてください。

## 操作方法

| 入力 | 動作 |
| --- | --- |
| 左ドラッグ | カメラを回転 (オービット) |
| マウスホイール | ズーム |
| `Space` | 点光源アニメーションの一時停止 / 再開 |
| `C` | アルベド色の切り替え (Gold / Copper / Silver / Red / Blue) |
| `+` / `-` | 露出の調整 |
| `Esc` | 終了 |

ウィンドウタイトルに FPS、現在のアルベド、露出が表示されます。

## ディレクトリ構成

```
DX12_PBR/
├── DX12_PBR.sln                  ソリューションファイル
├── README.md
└── DX12_PBR/
    ├── DX12_PBR.vcxproj          プロジェクトファイル (v145 / C++20)
    ├── DX12_PBR.vcxproj.filters
    ├── src/
    │   ├── main.cpp              ウィンドウ作成・メッセージループ・入力処理
    │   ├── Renderer.h / .cpp     D3D12 の初期化、PSO、描画処理
    │   └── Mesh.h                UV 球メッシュの生成
    └── shaders/
        ├── Common.hlsli          定数バッファ、BRDF、環境光、トーンマッピング
        ├── PbrVS.hlsl            PBR 頂点シェーダー
        ├── PbrPS.hlsl            PBR ピクセルシェーダー
        ├── SkyVS.hlsl            全画面三角形の頂点シェーダー
        └── SkyPS.hlsl            空の描画
```

## レンダリングの流れ

1. 前回このフレームリソースを使った GPU 処理の完了をフェンスで待機
2. フレーム定数 (カメラ行列・ライト情報) をアップロードヒープに書き込み
3. 全画面三角形で空を描画 (深度テストなし)
4. 7×7 個の球をルート定数でマテリアル (アルベド / メタリック / ラフネス) を切り替えながら描画
5. 点光源の位置に小さな発光球を描画
6. Present (VSync 有効) し、フェンスをシグナル

ルートシグネチャは次の 2 つのパラメーターだけで構成しています。

| スロット | 種類 | 内容 |
| --- | --- | --- |
| `b0` | ルート CBV | フレーム定数 (ViewProj, カメラ位置, ライト) |
| `b1` | ルート 32bit 定数 (24 個) | オブジェクト定数 (World 行列, マテリアル) |

## PBR の式

反射方程式の直接光部分:

```
Lo = Σ (kD * albedo / π + D * G * F / (4 * (N·V) * (N·L))) * radiance * (N·L)
```

- `F0 = lerp(0.04, albedo, metallic)`
- `D` : GGX 法線分布関数
- `G` : Smith の幾何減衰 (Schlick-GGX, `k = (roughness + 1)² / 8`)
- `F` : Schlick のフレネル近似

## 参考資料

- Brian Karis, "Real Shading in Unreal Engine 4", SIGGRAPH 2013
- Brian Karis, "Physically Based Shading on Mobile", 2014
- Krzysztof Narkowicz, "ACES Filmic Tone Mapping Curve", 2015
- [LearnOpenGL - PBR](https://learnopengl.com/PBR/Theory)
- [Microsoft DirectX-Graphics-Samples](https://github.com/microsoft/DirectX-Graphics-Samples)
