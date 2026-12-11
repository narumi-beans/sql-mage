# MAGE

[English](README.md) | 日本語

MAGE は MySQL と MariaDB のサーバーに接続するデスクトップクライアントです。C++17 と Qt 6 Widgets で書かれていて、macOS、Windows、Linux で同じソースから動きます。

## 機能

- 接続をフォルダーに分けて保存します。接続ごとに環境ラベル（Local、Production など）を付けると、ウィンドウに色が付き、どのサーバーを操作しているかが分かります。
- TCP または Unix ソケットで接続します。TLS と SSH トンネルを使えます。トンネルには OS の `ssh` コマンドを使うので、`~/.ssh/config`、鍵、SSH エージェントがそのまま効きます。
- サーバーがアイドル中の接続を切ったときは、自動で再接続します。
- データベースとテーブルを閲覧します。行は、条件ビルダーまたは `WHERE` 句の直接入力で絞り込みます。
- 行をその場で編集します。編集内容は保留中の変更としてまとめ、コミットする前に SQL を確認できます。
- テーブルの構造とインデックスをその場で変更します。
- SQL エディターには、シンタックスハイライト、補完、検索と置換があります。保存したクエリと実行履歴は接続ごとに残ります。
- クエリ結果のうちメモリーに保持する行数に上限があります。上限は **設定** で変更します。
- 行を TSV、CSV、JSON、Markdown、`INSERT` 文、`UPDATE` 文としてコピーします。
- テーブルや結果を CSV、JSON、SQL にストリームでエクスポートし、SQL ダンプをインポートします。
- ダークテーマとライトテーマがあります。
- UI は 6 言語に対応しています。[対応言語](#対応言語) を見てください。

## インストールする

MAGE のダウンロード配布はまだありません。CI がプラットフォームごとにパッケージをビルドし、ワークフローの成果物として残します。同じパッケージを手元でビルドする手順は [docs/RELEASING.md](docs/RELEASING.md) にあります。

### macOS

1. `MAGE-<version>-macos-arm64.dmg` を開きます。
2. **MAGE** を **Applications** にドラッグします。

dmg はまだ公証（notarization）を受けていません。macOS が MAGE を開かないときは、**システム設定 > プライバシーとセキュリティ** で **このまま開く** をクリックするか、次のコマンドで隔離フラグを外します。

```sh
xattr -dr com.apple.quarantine /Applications/MAGE.app
```

### Windows

`MAGE-<version>-windows-x64.exe` を実行します。インストーラーはスタートメニューの項目とアンインストーラーを追加します。インストーラーを使わない場合は、`MAGE-<version>-windows-x64.zip` を展開して `MAGE.exe` を実行します。

パッケージはまだコード署名されていないので、Windows SmartScreen が警告を出します。**詳細情報** をクリックし、**実行** をクリックします。

SSH トンネルには OpenSSH クライアントが必要です。OpenSSH クライアントは Windows 10 以降のオプション機能です。

### Linux

DEB は Ubuntu 24.04 向けにビルドしています。`apt` でインストールします。`apt` はディストリビューションの Qt 6 ライブラリも一緒に入れます。

```sh
sudo apt install ./mage_0.1.0_amd64.deb
mage
```

Flatpak のマニフェストは [packaging/flatpak](packaging/flatpak) にあります。MAGE はまだ Flathub にありません。ソースツリーから Flatpak をビルドしてインストールするには、次を実行します。

```sh
flatpak-builder --user --install --force-clean --install-deps-from=flathub \
    build-flatpak packaging/flatpak/io.github.narumi_beans.MAGE.yml
flatpak run io.github.narumi_beans.MAGE
```

## ソースからビルドする

CMake 3.21 以降、C++17 コンパイラー、Git、Qt 6.4 以降（Widgets、Svg、Network、LinguistTools）が必要です。

ビルドは MariaDB Connector/C をダウンロードし、共有ライブラリとしてビルドします。`mysql-client` や `libmysqlclient-dev` は不要です。Connector/C は、macOS と Linux では OpenSSL のヘッダーを必要とします。Windows では Schannel を使います。

### macOS

```sh
brew install cmake qt openssl@3
cmake -S . -B build -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build build -j
open build/MAGE.app
```

### Linux（Ubuntu 24.04）

```sh
sudo apt install build-essential cmake git pkg-config qt6-base-dev qt6-svg-dev \
    qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools libgl-dev libssl-dev libzstd-dev libsecret-1-dev
cmake -S . -B build
cmake --build build -j
./build/mage
```

### Windows

1. Qt オンラインインストーラーで Qt 6（MSVC 2022 64-bit）を入れます。
2. Visual Studio 2022（C++ ワークロード）、CMake、Ninja、Git を入れます。
3. **x64 Native Tools Command Prompt for VS 2022** で次のコマンドを実行します。Qt のパスは自分の環境に合わせます。

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
cmake --build build
cmake --install build --prefix build\stage
build\stage\MAGE.exe
```

`cmake --install` は `windeployqt` を実行し、`libmariadb.dll` と MSVC ランタイムを `MAGE.exe` の隣にコピーします。

### システムのクライアントライブラリを使う

OS に入っている MySQL または MariaDB のクライアントライブラリをリンクするには、同梱の Connector/C を無効にします。

```sh
cmake -S . -B build -DMAGE_BUNDLED_MARIADB=OFF
```

このとき CMake は pkg-config で `mysqlclient` または `libmariadb` を探します。ライブラリが別の場所にあるときは `-DMYSQL_ROOT=<prefix>` を渡します。Oracle の `libmysqlclient` は GPLv2 です。これをリンクしたバイナリは GPL でしか配布できません。

## テストを実行する

```sh
ctest --test-dir build --output-on-failure
```

`tst_db` と `tst_e2e` は実際の MySQL サーバーに接続します。接続先は `MAGE_TEST_MYSQL` に `host:port:user:password` の形式で渡します。未設定のとき、これらのテストは SKIP されますが、`ctest` は成功として報告します。

```sh
docker run -d --name mage-test-mysql -e MYSQL_ROOT_PASSWORD=magetest -p 127.0.0.1:13306:3306 mysql:8.4
MAGE_TEST_MYSQL=127.0.0.1:13306:root:magetest ctest --test-dir build --output-on-failure
```

### SSH トンネルのテスト

`tst_ssh` はテスト用の SSH サーバーを経由して MySQL に接続します。`ci/ssh-test-env.sh up` は、SSH サーバーのコンテナを 127.0.0.1:12222 に起動し、`mage-test-mysql` と同じ Docker ネットワークにつなぎます。`MAGE_TEST_SSH` が未設定のとき、`tst_ssh` は SKIP されます。

```sh
ci/ssh-test-env.sh up
MAGE_TEST_MYSQL=127.0.0.1:13306:root:magetest \
MAGE_TEST_SSH=127.0.0.1:12222:mage:magepass:$PWD/.ssh-test/id_ed25519_test:mage-test-mysql:3306 \
    ctest --test-dir build --output-on-failure
ci/ssh-test-env.sh down
```

`MAGE_TEST_SSH` の形式は `SSHホスト:SSHポート:SSHユーザー:SSHパスワード:秘密鍵のパス:MySQLホスト:MySQLポート` です。MySQL のホストとポートは SSH サーバーから見た値です。`up` は、このテスト用コンテナだけが受け付ける鍵を `.ssh-test/` に作ります。テストは `[127.0.0.1]:12222` のホスト鍵を `~/.ssh/known_hosts` に追加します。`down` は SSH サーバーのコンテナ、イメージ、ネットワークを削除します。`down` は `mage-test-mysql` を削除しません。

### Docker で Linux のビルドとパッケージを確認する

`ci/linux/verify-package.sh` は、Ubuntu 24.04 のコンテナで MAGE をビルドし、テストを実行し、DEB を作り、別の新しいコンテナに DEB をインストールして、インストール後のアプリケーションを確認します。CI も同じスクリプトを実行します。

```sh
MAGE_TEST_MYSQL=host.docker.internal:13306:root:magetest ci/linux/verify-package.sh
```

## データの保存場所

| データ | macOS | Linux | Windows |
|---|---|---|---|
| 接続情報（`connections.json`） | `~/Library/Preferences/MAGE/MAGE/` | `~/.config/MAGE/MAGE/` | `%LOCALAPPDATA%\MAGE\MAGE\` |
| 保存したクエリと実行履歴（`queries/<接続ID>.json`） | `~/Library/Application Support/MAGE/MAGE/` | `~/.local/share/MAGE/MAGE/` | `%APPDATA%\MAGE\MAGE\` |
| 設定（テーマ、言語、行数の上限） | `~/Library/Preferences/com.mage.MAGE.plist` | `~/.config/MAGE/MAGE.conf` | レジストリキー `HKEY_CURRENT_USER\Software\MAGE\MAGE` |

Flatpak 版は、同じファイルを `~/.var/app/io.github.narumi_beans.MAGE/` の下に置きます。

## パスワードの保存

既定では、接続のパスワードは `connections.json` に平文で入ります。MAGE はこのファイルをモード 0600 で作るので、読めるのは自分のユーザーアカウントだけです。

パスワードをこのファイルに入れたくないときは、**設定** で OS の資格情報ストアを有効にします。MAGE はパスワードを、macOS のキーチェーン、Windows の資格情報マネージャー、または Linux デスクトップの Secret Service（GNOME Keyring や KWallet）に保存します。

## 対応言語

UI は日本語、英語、簡体字中国語、スペイン語、韓国語、ブラジルポルトガル語で使えます。MAGE は OS の言語に従います。別の言語は **設定** で選べます。OS の言語がこの一覧にないときは、英語になります。

## ライセンス

MAGE は [MIT License](LICENSE) で公開しています。

パッケージには、それぞれのライセンスに従う次のコンポーネントが入っています。

| コンポーネント | ライセンス | 同梱の形 |
|---|---|---|
| Qt 6 | LGPL-3.0 | macOS と Windows のパッケージに共有ライブラリとして入ります。DEB と Flatpak は、ディストリビューションまたはランタイムの Qt を使います。 |
| MariaDB Connector/C | LGPL-2.1 | すべてのパッケージに共有ライブラリ `libmariadb` として入ります。 |
| OpenSSL | Apache-2.0 | macOS のパッケージに共有ライブラリとして入ります。ほかのプラットフォームは OS の TLS ライブラリを使います。 |
| QtKeychain | BSD-3-Clause | 静的にリンクします。 |

Qt と Connector/C は共有ライブラリなので、自分でビルドしたものに差し替えられます。ライセンスの全文は各パッケージと一緒にインストールされます。
