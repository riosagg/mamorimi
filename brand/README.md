# mamorimiのロゴとアイコン

採用したのは、人物の両側に高さの違う波を描いた [v2](v2/) です。このフォルダ直下の画像は比較用の旧案です。

| 用途 | 原稿 |
| --- | --- |
| ページの見出し | [文字入りロゴ](v2/mamorimi-logo.svg) |
| ブラウザーのタブ | [小さな表示用のアイコン](v2/mamorimi-favicon.svg) |
| スマホのホーム画面 | [正方形のアイコン](v2/mamorimi-icon.svg) から書き出した [180 × 180 pxのPNG](v2/mamorimi-touch.png) |

書き込みページ、利用者ガイド、技術紹介ページは、それぞれの `brand/` に画像を同梱します。C3とS3の設定画面とダッシュボードは、画像をHTMLに埋め込んで本体だけで表示します。

原稿の変更後は、リポジトリのルートで次のコマンドを実行します。確認だけなら2行目を使います。

```sh
python3 tools/sync-brand.py
python3 tools/sync-brand.py --check
```

正方形の原稿を変更したときは、同期の前に次のコマンドでホーム画面用のPNGを作り直します。端末が角を丸めても縁が残らないよう、背景は全面を緑にします。

```sh
rsvg-convert --background-color '#10533f' --width 180 --height 180 brand/v2/mamorimi-icon.svg |
  magick - +dither -colors 32 -strip -define png:exclude-chunks=date,time PNG8:brand/v2/mamorimi-touch.png
```
