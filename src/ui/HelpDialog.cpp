#include "ui/HelpDialog.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidget>
#include <QTextBrowser>
#include <QTextDocument>
#include <QVBoxLayout>

namespace {

QString translated(const char *text)
{
    return QCoreApplication::translate("HelpDialog", text);
}

// The Control key on every platform; Qt reports it as Meta on macOS, where Cmd+Space is the system's.
QKeySequence completeKey()
{
#ifdef Q_OS_MACOS
    return QKeySequence(Qt::META | Qt::Key_Space);
#else
    return QKeySequence(Qt::CTRL | Qt::Key_Space);
#endif
}

QKeySequence replaceKey()
{
#ifdef Q_OS_MACOS
    return QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F);
#else
    return QKeySequence(Qt::CTRL | Qt::Key_H);
#endif
}

// One paragraph of the guide. A key row lists the shortcuts that do the same thing, in the platform's own names.
struct Block {
    enum Kind { Heading, Paragraph, Bullet, Note, Key } kind;
    const char *text;
    QList<QKeySequence> keys;

    static Block heading(const char *t) { return {Heading, t, {}}; }
    static Block paragraph(const char *t) { return {Paragraph, t, {}}; }
    static Block bullet(const char *t) { return {Bullet, t, {}}; }
    static Block note(const char *t) { return {Note, t, {}}; }
    static Block key(const QList<QKeySequence> &keys, const char *t) { return {Key, t, keys}; }
};

struct Topic {
    const char *title;
    QList<Block> blocks;
};

const QList<Topic> &topics()
{
    static const QList<Topic> all = {
        {QT_TRANSLATE_NOOP("HelpDialog", "はじめに"), {
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "MAGE は、MySQL・MariaDB・PostgreSQL・SQL Server・SQLite に接続して、テーブルの閲覧と編集、SQL の実行、データの取り込みと書き出しができるデスクトップクライアントです。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "基本の流れ")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "接続一覧で「＋」を押し、データベースの種類を選んで接続先を登録します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "登録した接続をダブルクリックすると、作業ウィンドウが開きます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "左ペインのテーブルをクリックするとデータが開きます。SQL エディタを開いて、SQL を書いて実行することもできます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "テーブルの編集は、コミットするまでデータベースに反映されません。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "画面の構成")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "接続一覧：登録した接続の一覧です。起動するとこの画面が開きます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "作業ウィンドウ：上にツールバー、左にテーブル・保存したクエリ・履歴、中央に作業タブ、右に選択中の行の詳細、下にコンソールがあります。")),
            Block::note(QT_TRANSLATE_NOOP("HelpDialog", "このヘルプは、ヘルプメニューの「使い方」からいつでも開けます。左の目次から項目を選び、上の検索欄で言葉を探すこともできます。")),
            Block::key({QKeySequence(QKeySequence::HelpContents)}, QT_TRANSLATE_NOOP("HelpDialog", "このヘルプを開く")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "接続を登録する"), {
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "接続一覧の「＋」、またはファイルメニューの「新規接続…」から登録します。")),
            Block::key({QKeySequence(QKeySequence::New)}, QT_TRANSLATE_NOOP("HelpDialog", "新規接続を登録する")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "データベースの種類")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "MySQL・PostgreSQL・SQLite・SQL Server から選びます。MariaDB に接続するときは MySQL を選びます。")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "「グループ追加」で、接続をまとめるグループを作れます。新しい接続は、選択中の項目と同じグループに入ります。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "MySQL・PostgreSQL・SQL Server の入力項目")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "名前（必須）：接続一覧に表示する名前です。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "ラベル：Local・Development・Staging・Production から選びます。ステータスバーと接続一覧に色付きで表示されるので、本番環境の取り違えを防げます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "接続方式：Host/IP か Socket を選びます。Socket では、ソケットファイルのパスを入力します。SQL Server は Host/IP のみです。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "ホスト・ポート・ユーザー・パスワード：接続先の情報です。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "データベース：省略できます。省略したときは、接続後に「データベースを開く」で選びます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "SSL モード：PREFERRED・DISABLED・REQUIRED・VERIFY_CA・VERIFY_IDENTITY から選びます。鍵・証明書・CA 証明書のファイルも指定できます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "SSH 経由で接続する")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "「SSH 経由で接続」をオンにすると、踏み台サーバー（サーバー・ポート・ユーザー・パスワード）を経由して接続します。秘密鍵を使うときは「SSH 鍵を使う」をオンにして、鍵を読み込みます。秘密鍵が空のときは ~/.ssh/config の設定を使います。")),
            Block::note(QT_TRANSLATE_NOOP("HelpDialog", "SSH にはお使いの環境の ssh コマンドを使います。Windows では、OpenSSH クライアントのインストールが必要です。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "SQLite")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "ファイルの欄で、既存のデータベースファイルを「開く…」か、「新規作成…」で空のファイルを作ります。SQLite にはサーバーも SSH もありません。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "テスト・保存・接続")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "テスト：接続できるかを確認します。成功すると、サーバーのバージョンと暗号化（TLS）の状態が表示されます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "保存：設定を保存します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "接続：保存して、そのまま接続します。")),
            Block::note(QT_TRANSLATE_NOOP("HelpDialog", "パスワードの保存先は、設定の「一般」で、connections.json か OS の資格情報ストアから選べます。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "接続一覧の操作"), {
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "フィルター欄：名前・グループ名・ラベルで絞り込みます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "接続をダブルクリック（または Enter）：接続します。グループでは、開閉します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "ドラッグ＆ドロップ：接続の並べ替えと、グループへの出し入れ、グループの並べ替えができます。フィルター中は使えません。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "接続を右クリック：接続・編集・名前を変更・複製・削除。複製すると「名前 (コピー)」ができ、保存済みのパスワードも引き継がれます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "グループを右クリック：名前を変更します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "ウィンドウメニューの「接続一覧」：閉じた一覧をもう一度表示します。")),
            Block::key({QKeySequence(Qt::Key_F2)}, QT_TRANSLATE_NOOP("HelpDialog", "選択した接続・グループの名前を変更する")),
            Block::key({QKeySequence(Qt::Key_Escape)}, QT_TRANSLATE_NOOP("HelpDialog", "フィルターを消す（もう一度押すと一覧を閉じる）")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "一覧の上部には、テーマの切り替えと設定のボタンもあります。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "作業ウィンドウの見かた"), {
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "ツールバー")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "左・下・右ペインの表示切り替え。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "×（クエリを停止／変更を取り消す）：クエリの実行中は実行を止めます。テーブルに未コミットの変更があるときは、変更を取り消します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "変更をコミット：テーブルの変更をデータベースに書き込みます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "変更をプレビュー：これから実行される SQL を確認して、そこからコミットか破棄ができます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "データベースを開く／SQL エディタ（新しいクエリタブ）。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "左ペイン")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "アイテム：関数とテーブル（ビューを含む）の一覧です。クリックで開きます。★は先頭に固定したテーブルです。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "クエリ：保存したクエリです。ダブルクリックで開き、右クリックで削除できます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "履歴：実行した SQL です（接続ごとに 500 件まで）。ダブルクリックで新しいタブに開きます。")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "検索欄は 3 つのタブで共通ですが、検索語はタブごとに保持されます。検索欄の隣の「＋」から、新規テーブル・新規ビュー・新規関数を作れます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "テーブルの右クリックメニュー")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "テーブルを開く・構造を開く・インポート・エクスポート。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "SELECT 文を SQL エディタで開く。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "テーブル名・CREATE TABLE 文・各種スクリプトをコピー。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "複製・名前を変更・先頭に固定。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "項目の概要：エンジン・推定行数・データサイズなどを表示します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "データを空にする（TRUNCATE）・削除：確認が出ます。元には戻せません。")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "複数のテーブルを選択すると、まとめてエクスポートや削除ができます。")),
            Block::key({QKeySequence(Qt::Key_F2)}, QT_TRANSLATE_NOOP("HelpDialog", "テーブルの名前を変更する")),
            Block::key({QKeySequence(Qt::Key_Delete)}, QT_TRANSLATE_NOOP("HelpDialog", "選択したテーブルを削除する")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "右ペイン")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "選択した行（テーブルでも SQL の結果でも）のすべてのカラムを、読み取り専用で表示します。検索欄でカラム名を絞り込めます。行を選んでいないときは、テーブルの情報（サイズ・行数・コメント）を表示します。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "コンソール")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "実行した SQL を時刻付きで記録します。エラーも残ります。「ログを消去」で消せます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "作業タブ")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "同じテーブルをもう一度開くと、開いているタブに移動します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "タブを右クリック：閉じる・他を閉じる・右側を閉じる・すべて閉じる。中クリックでも閉じます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "最後のタブの右の「＋」で、新しいクエリタブを開きます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "ステータスバー")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "「ラベル | 種類 バージョン : TLS : 接続名 : データベース : テーブル」の形で、いまの接続先を表示します。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "データベースを開く・切り替える"), {
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_K)}, QT_TRANSLATE_NOOP("HelpDialog", "データベースを開く")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "一覧から選んで、Enter か「開く」を押します。入力すると絞り込まれます。「新規…」で、データベース（MySQL 以外ではスキーマ）を作れます。SQL Server では、サーバー上のデータベースも選びます。")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "SQL エディタで USE を実行しても、切り替わります。切り替えると、開いているテーブルのタブは閉じます。未コミットの変更があるときは、確認が出ます。")),
            Block::note(QT_TRANSLATE_NOOP("HelpDialog", "SQLite は 1 つのファイルが 1 つのデータベースなので、切り替えはありません。")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_P)}, QT_TRANSLATE_NOOP("HelpDialog", "クイックオープン：テーブルや保存したクエリを名前で探して開く")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "SQL エディタ"), {
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "実行する")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_Return)}, QT_TRANSLATE_NOOP("HelpDialog", "カーソル位置の文を実行する（範囲を選択していれば、選択部分）")),
            Block::key({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Return)}, QT_TRANSLATE_NOOP("HelpDialog", "すべての文を実行する")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "複数の文は ; で区切って順に実行します。エラーが出ると、そこで止まります。結果は「結果 1」「結果 2」…のタブに出ます。実行中は、ツールバーの × で止められます。")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "結果の最大行数は、ツールバーの数値（制限なし〜500,000）で変えられます。既定は 10,000 行です。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "補完")),
            Block::key({completeKey()}, QT_TRANSLATE_NOOP("HelpDialog", "補完の候補を出す")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "2 文字入力すると、候補が自動で出ます。候補は、テーブル・ビュー・カラム・データベース・キーワード・関数です。↑↓で選び、Enter か Tab で確定、Esc で閉じます。設定でオフにできます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "整形")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "「整形」で SQL を読みやすく整え、「圧縮」で短くまとめます。範囲を選択していれば、その部分だけが対象です。メニューから、インデント（スペース 2・4・8、タブ）を選べます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "検索と置換")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_F)}, QT_TRANSLATE_NOOP("HelpDialog", "検索バーを開く")),
            Block::key({replaceKey()}, QT_TRANSLATE_NOOP("HelpDialog", "置換バーを開く")),
            Block::key({QKeySequence(Qt::Key_F3), QKeySequence(Qt::SHIFT | Qt::Key_F3)}, QT_TRANSLATE_NOOP("HelpDialog", "次を検索／前を検索")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "「Aa」は大文字小文字を区別、「ab」は単語単位、「.*」は正規表現です。検索バーでは、Enter で次、Shift+Enter で前へ移動し、Esc で閉じます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "保存と読み込み")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "保存…：名前を付けて、左ペインの「クエリ」タブに保存します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "SQL をファイルに保存：実行のメニュー、またはファイルメニューの「SQL を別名で保存…」から、.sql ファイルに書き出します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "SQL ファイルを開く：新しいクエリタブにファイルを開きます。最近開いたファイルは、ファイルメニューの「最近使ったファイル」にあります。")),
            Block::key({QKeySequence(QKeySequence::Open)}, QT_TRANSLATE_NOOP("HelpDialog", "SQL ファイルを開く")),
            Block::key({QKeySequence(QKeySequence::SaveAs)}, QT_TRANSLATE_NOOP("HelpDialog", "SQL を別名で保存する")),
            Block::key({QKeySequence(QKeySequence::AddTab)}, QT_TRANSLATE_NOOP("HelpDialog", "新しいクエリタブを開く")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "ツールバーの歯車で、フォントサイズ・行の折り返し・不可視文字の表示・現在の行の強調を切り替えられます。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "クエリの結果"), {
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "複数の文を実行すると、結果がタブに分かれます。エラーがあったときは、エラーの出た結果が最初に表示されます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "更新系の文は、「N 行に影響しました」と表示されます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "フッターに、行数と実行時間（ミリ秒）が出ます。最大行数に達したときは、その旨が表示されます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "NULL は灰色の斜体で表示されます。長い値は 500 文字で切って表示します。改行は ↵ で表します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "行を選ぶと、右ペインに全カラムの値が出ます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "コピー")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "結果を右クリックして、コピー・列名付きでコピー・形式を指定してコピー（CSV・JSON・Markdown 表・INSERT 文）を選べます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "書き出し")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "フッターの「エクスポート…」で、結果をファイルに書き出せます。表示が先頭の行だけのときは、「再実行してすべて書き出す」か「表示中の行だけ書き出す」を選べます。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "テーブルを見る・編集する"), {
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "閲覧")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "下部の「データ」「構造」「インデックス」で表示を切り替えます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "ページ送り：1 ページの行数は設定で変えられます（既定は 300 行）。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "並べ替え：列見出しをクリックすると、昇順→降順→解除の順に切り替わります。サーバー側で並べ替えます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "列の操作：「列」ボタンで表示する列を選べます。列見出しをドラッグすると並べ替えられ、右クリックで、列名のコピー・非表示・この列でフィルタリング・列幅の自動調整・表示のリセットができます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "編集する")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "セルをダブルクリックすると、その場で編集できます。変更はすぐには書き込まれず、変更したセルは太字と色で、追加した行は先頭の「+」で、削除する行は取り消し線で表示されます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "行を追加：「＋ 行」か、右クリックの「新しい行を追加」。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "右クリック：NULL にする・空文字にする・デフォルト値にする。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "貼り付け：1 つの値は、選択したすべての行に入ります。表形式のテキストは、選んだセルから貼り付けられます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "値を拡大表示：長い値や JSON を読みやすく表示します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "クイックフィルター：セルの値で、すぐに絞り込めます。")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_D)}, QT_TRANSLATE_NOOP("HelpDialog", "選択した行を複製する")),
            Block::key({QKeySequence(Qt::Key_Delete)}, QT_TRANSLATE_NOOP("HelpDialog", "選択した行を削除する")),
            Block::note(QT_TRANSLATE_NOOP("HelpDialog", "主キーのないテーブルでは、すべてのカラムの値が一致する行を対象に更新・削除します。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "コミットと取り消し")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "編集は、コミットするまでデータベースに書き込まれません。ツールバーの「変更をプレビュー」で、実行される SQL を確認できます。エラーが出たときは、変更は保留のままです。取り消すには、ツールバーの × か、プレビューの「変更を破棄」を使います。")),
            Block::key({QKeySequence(QKeySequence::Save)}, QT_TRANSLATE_NOOP("HelpDialog", "変更をコミットする")),
            Block::key({QKeySequence(QKeySequence::Undo), QKeySequence(QKeySequence::Redo)}, QT_TRANSLATE_NOOP("HelpDialog", "編集を元に戻す／やり直す")),
            Block::note(QT_TRANSLATE_NOOP("HelpDialog", "タブを閉じるとき、ページを移動するとき、データベースを切り替えるときに、未コミットの変更があると確認が出ます。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "テーブルのフィルター"), {
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_F)}, QT_TRANSLATE_NOOP("HelpDialog", "フィルターバーを表示／非表示にする")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "「列」「条件」「値」を指定して絞り込みます。条件は、= ・ <> ・ < ・ > ・ <= ・ >= ・ IN ・ NOT IN ・ IS NULL ・ IS NOT NULL ・ BETWEEN ・ LIKE のほか、「含む」「含まない」「前方一致」「後方一致」（大文字小文字を区別する版もあります）から選べます。")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "列に「任意の列」を選ぶと、すべての列が対象になります。「SQL を直接入力」を選ぶと、WHERE 句を自分で書けます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "各行のチェックで、その条件を有効／無効にします。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "「SQL」で、いまのフィルターを SQL で確認できます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "「エクスポート」で、絞り込んだ結果を書き出せます。")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_I)}, QT_TRANSLATE_NOOP("HelpDialog", "条件を追加する")),
            Block::key({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I)}, QT_TRANSLATE_NOOP("HelpDialog", "条件を削除する")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_Return)}, QT_TRANSLATE_NOOP("HelpDialog", "すべての条件を適用する")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_Up), QKeySequence(Qt::CTRL | Qt::Key_Down)}, QT_TRANSLATE_NOOP("HelpDialog", "上の条件／下の条件へ移動する")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "構造とインデックス"), {
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "MySQL では、「構造」タブで列を直接編集できます（ALTER TABLE として実行されます）。ほかのデータベースでは、読み取り専用で表示します。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "構造")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "セルを編集して、列名・型・NULL 可否・デフォルト値などを変更します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "「＋ 列」で追加します。上下の矢印で順序を変えられます。右クリックで、列の複製・NULL にする・削除などができます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "上部のテーブル名を書き換えて Enter を押すと、テーブル名を変更できます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "「DDL」で、CREATE 文を確認してコピーできます。「トリガー」で、トリガーの追加と削除ができます（MySQL）。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "変更は、テーブルの編集と同じようにコミットするまで保留されます。列やインデックスの削除は、データが失われるので確認が出ます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "インデックス")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "「＋ インデックス」で追加します。ダブルクリックで編集、右クリックで削除できます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "チェックした列が、上から順にキーになります。上下のボタンで順序を変えられます。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "インポートとエクスポート"), {
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "エクスポート")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "テーブルの右クリック、結果の「エクスポート…」、フィルターバーの「エクスポート」、データの右クリック「ページを書き出す」から書き出せます。形式は、CSV・JSON・SQL（MySQL のみ）です。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "CSV：区切り文字・引用符・ヘッダー行・NULL の表し方・改行・文字コード（UTF-8／BOM 付き）を選べます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "列の選択：書き出す列を選べます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "複数のテーブルを選んだときは、形式を選んでから、保存先のフォルダを指定します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "大きなデータはバックグラウンドで処理され、進行状況から中止できます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "インポート")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "テーブルを右クリックして「インポート…」を選ぶと、CSV か SQL ファイルを取り込めます。200 行ずつ書き込み、エラーが出たときは取り込みを取り消します。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "SQL ファイルのインポート")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "ファイルメニューの「SQL ファイルをインポート…」で、ファイル内の文を順に実行します。同じ名前のテーブルは置き換えられることがあります。途中でエラーになると、そこまでの変更は元に戻りません。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "データベース全体のエクスポート")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "ファイルメニューの「データベース全体をエクスポート（SQL）…」で、データベース全体を .sql ファイルに書き出します（MySQL のみ）。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "ツール"), {
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "プロセス一覧")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "ツールメニューの「プロセス一覧…」で、サーバー上で動いている処理を確認できます（SQLite 以外）。「更新」で最新にし、「2 秒ごとに自動更新」もできます。選んだ処理は「終了」で止められます。自分のセッションは終了できません。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "データベース内を検索")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "ツールメニューの「データベース内を検索…」で、文字列を含むカラムを、データベース全体から探します。「部分一致」か「完全一致」を選べます。結果をダブルクリックすると、そのカラムで絞り込んだテーブルが開きます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "クイックオープン")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "移動メニューの「クイックオープン…」で、テーブルや保存したクエリを名前から探して開きます。↑↓で選び、Enter で開きます。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "セーフモード"), {
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "SQL エディタでの操作ミスを防ぐ仕組みです。設定の「セーフモード」で選びます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "無効：確認なしで実行します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "破壊的な文を確認：WHERE のない UPDATE・DELETE、DROP、TRUNCATE、ALTER ... DROP を実行する前に確認します。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "読み取り専用：SELECT・SHOW・DESCRIBE・EXPLAIN・USE・SET だけを実行できます。")),
            Block::note(QT_TRANSLATE_NOOP("HelpDialog", "セーフモードが対象にするのは、クエリタブの実行です。テーブルタブの編集とコミットには効きません。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "設定"), {
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "ファイルメニューの「設定…」（または接続一覧の歯車）で開きます。変更はすぐに反映されます。")),
            Block::key({QKeySequence(QKeySequence::Preferences)}, QT_TRANSLATE_NOOP("HelpDialog", "設定を開く")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "一般")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "言語：システムに合わせるか、言語を選びます。変更は再起動後に反映されます（「今すぐ再起動」で再起動できます）。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "テーマ：ライトかダークを選びます。表示メニューからも切り替えられます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "フッターに Narumi ちゃんを表示する：フッターのキャラクターの表示と非表示を切り替えます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "パスワードの保存先：connections.json（既定）か、OS の資格情報ストアを選びます。切り替えると、保存済みのパスワードも移されます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "テーブル")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "ページあたりの行数：100・300・500・1,000 から選びます。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "削除前に確認する：行を削除するときに確認を出します。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "エディタ")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "フォントサイズ・行の折り返し・不可視文字の表示・現在の行を強調。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "整形のインデント：スペース 2・4・8、またはタブ。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "クエリ結果の最大行数：クエリタブが読み込む行数の上限です。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "補完を有効にする：入力中の補完候補の表示を切り替えます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "セーフモード・キーマップ・保存場所")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "セーフモード：前の項目を参照してください。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "キーマップ：すべてのコマンドとショートカットの一覧です（表示のみで、変更はできません）。")),
            Block::bullet(QT_TRANSLATE_NOOP("HelpDialog", "保存場所：接続・保存したクエリ・設定のファイルの場所を開けます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "表示メニュー")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "表示メニューで、テーマの切り替えと、左ペイン・右ペイン・コンソールの表示／非表示を切り替えられます。")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "ショートカット一覧"), {
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "表示は、お使いの OS に合わせています。ここに載っていないコマンドは、設定の「キーマップ」で確認できます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "全般")),
            Block::key({QKeySequence(QKeySequence::New)}, QT_TRANSLATE_NOOP("HelpDialog", "新規接続")),
            Block::key({QKeySequence(QKeySequence::AddTab)}, QT_TRANSLATE_NOOP("HelpDialog", "新規クエリタブ")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_K)}, QT_TRANSLATE_NOOP("HelpDialog", "データベースを開く")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_P)}, QT_TRANSLATE_NOOP("HelpDialog", "クイックオープン")),
            Block::key({QKeySequence(QKeySequence::Open)}, QT_TRANSLATE_NOOP("HelpDialog", "SQL ファイルを開く")),
            Block::key({QKeySequence(QKeySequence::SaveAs)}, QT_TRANSLATE_NOOP("HelpDialog", "SQL を別名で保存")),
            Block::key({QKeySequence(QKeySequence::Save)}, QT_TRANSLATE_NOOP("HelpDialog", "変更をコミット")),
            Block::key({QKeySequence(QKeySequence::Close)}, QT_TRANSLATE_NOOP("HelpDialog", "タブを閉じる（タブがないときはウィンドウを閉じる）")),
            Block::key({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W)}, QT_TRANSLATE_NOOP("HelpDialog", "ウィンドウを閉じる")),
            Block::key({QKeySequence(QKeySequence::Preferences)}, QT_TRANSLATE_NOOP("HelpDialog", "設定")),
            Block::key({QKeySequence(QKeySequence::HelpContents)}, QT_TRANSLATE_NOOP("HelpDialog", "使い方")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "SQL エディタ")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_Return)}, QT_TRANSLATE_NOOP("HelpDialog", "カーソル位置の文を実行")),
            Block::key({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Return)}, QT_TRANSLATE_NOOP("HelpDialog", "すべて実行")),
            Block::key({completeKey()}, QT_TRANSLATE_NOOP("HelpDialog", "補完")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_F)}, QT_TRANSLATE_NOOP("HelpDialog", "検索")),
            Block::key({replaceKey()}, QT_TRANSLATE_NOOP("HelpDialog", "置換")),
            Block::key({QKeySequence(Qt::Key_F3), QKeySequence(Qt::SHIFT | Qt::Key_F3)}, QT_TRANSLATE_NOOP("HelpDialog", "次を検索／前を検索")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "テーブル")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_F)}, QT_TRANSLATE_NOOP("HelpDialog", "フィルターの表示／非表示")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_I)}, QT_TRANSLATE_NOOP("HelpDialog", "条件を追加")),
            Block::key({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I)}, QT_TRANSLATE_NOOP("HelpDialog", "条件を削除")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_Return)}, QT_TRANSLATE_NOOP("HelpDialog", "条件をすべて適用")),
            Block::key({QKeySequence(Qt::CTRL | Qt::Key_D)}, QT_TRANSLATE_NOOP("HelpDialog", "行を複製")),
            Block::key({QKeySequence(Qt::Key_Delete)}, QT_TRANSLATE_NOOP("HelpDialog", "行を削除")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "左ペイン・接続一覧")),
            Block::key({QKeySequence(Qt::Key_F2)}, QT_TRANSLATE_NOOP("HelpDialog", "名前を変更")),
            Block::key({QKeySequence(Qt::Key_Delete)}, QT_TRANSLATE_NOOP("HelpDialog", "テーブルを削除（左ペイン）")),
            Block::key({QKeySequence(Qt::Key_Escape)}, QT_TRANSLATE_NOOP("HelpDialog", "フィルターを消す（接続一覧）")),
        }},
        {QT_TRANSLATE_NOOP("HelpDialog", "困ったときは"), {
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "編集したのに、データベースに反映されない")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "テーブルの編集は、コミットするまで書き込まれません。ツールバーの「変更をコミット」を押してください。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "結果が途中までしか出ない")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "クエリタブには結果の最大行数があります。SQL エディタのツールバーか設定で、上限を変えてください。結果のエクスポートでは、再実行してすべて書き出せます。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "接続できない")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "接続の編集画面の「テスト」で、エラーの内容を確認できます。ホスト・ポート・ユーザー・パスワードのほか、SSL モードと SSH の設定も見直してください。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "本番環境を誤って操作したくない")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "接続のラベルを Production にすると、ステータスバーと一覧に目立つ色で表示されます。あわせて、設定のセーフモードを「破壊的な文を確認」か「読み取り専用」にすると安心です。")),
            Block::heading(QT_TRANSLATE_NOOP("HelpDialog", "言語を変えたい")),
            Block::paragraph(QT_TRANSLATE_NOOP("HelpDialog", "設定の「一般」で言語を選び、再起動してください。")),
        }},
    };
    return all;
}

QString renderTopic(const Topic &topic)
{
    QString out = QStringLiteral("<h2>%1</h2>").arg(translated(topic.title).toHtmlEscaped());
    enum { None, List, Table } open = None;
    const auto close = [&] {
        if (open == List)
            out += QStringLiteral("</ul>");
        else if (open == Table)
            out += QStringLiteral("</table>");
        open = None;
    };
    for (const Block &block : topic.blocks) {
        const QString text = translated(block.text).toHtmlEscaped();
        if (block.kind != Block::Bullet && open == List)
            close();
        if (block.kind != Block::Key && open == Table)
            close();
        switch (block.kind) {
        case Block::Heading:
            out += QStringLiteral("<h3>%1</h3>").arg(text);
            break;
        case Block::Paragraph:
            out += QStringLiteral("<p>%1</p>").arg(text);
            break;
        case Block::Note:
            out += QStringLiteral("<p><i>%1</i></p>").arg(text);
            break;
        case Block::Bullet:
            if (open != List) {
                out += QStringLiteral("<ul>");
                open = List;
            }
            out += QStringLiteral("<li>%1</li>").arg(text);
            break;
        case Block::Key: {
            if (open != Table) {
                out += QStringLiteral("<table cellspacing='0' cellpadding='3'>");
                open = Table;
            }
            QStringList names;
            for (const QKeySequence &sequence : block.keys)
                names << sequence.toString(QKeySequence::NativeText).toHtmlEscaped();
            out += QStringLiteral("<tr><td><b>%1</b>&nbsp;&nbsp;</td><td>%2</td></tr>")
                       .arg(names.join(QStringLiteral(" / ")), text);
            break;
        }
        }
    }
    close();
    return out;
}

QString plainText(const QString &html)
{
    QTextDocument document;
    document.setHtml(html);
    return document.toPlainText();
}

}  // namespace

QStringList HelpDialog::topicTitles()
{
    QStringList titles;
    for (const Topic &topic : topics())
        titles << translated(topic.title);
    return titles;
}

QString HelpDialog::topicHtml(int index)
{
    return index >= 0 && index < topics().size() ? renderTopic(topics().at(index)) : QString();
}

HelpDialog::HelpDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("使い方"));
    resize(900, 640);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 12);
    layout->setSpacing(10);

    auto *body = new QHBoxLayout;
    body->setSpacing(12);
    auto *side = new QVBoxLayout;
    side->setSpacing(8);
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("helpSearch"));
    m_search->setPlaceholderText(tr("ヘルプを検索"));
    m_search->setClearButtonEnabled(true);
    m_topics = new QListWidget(this);
    m_topics->setObjectName(QStringLiteral("helpTopics"));
    side->addWidget(m_search);
    side->addWidget(m_topics, 1);
    auto *sideHost = new QWidget(this);
    sideHost->setLayout(side);
    sideHost->setFixedWidth(230);
    side->setContentsMargins(0, 0, 0, 0);

    m_text = new QTextBrowser(this);
    m_text->setObjectName(QStringLiteral("helpText"));
    m_text->setOpenLinks(false);
    body->addWidget(sideHost);
    body->addWidget(m_text, 1);
    layout->addLayout(body, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    for (int i = 0; i < topics().size(); ++i) {
        auto *item = new QListWidgetItem(translated(topics().at(i).title), m_topics);
        item->setData(Qt::UserRole, i);
        m_haystack << plainText(renderTopic(topics().at(i))).toCaseFolded();
    }
    connect(m_topics, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        m_text->setHtml(item ? topicHtml(item->data(Qt::UserRole).toInt()) : QString());
    });
    connect(m_search, &QLineEdit::textChanged, this, &HelpDialog::filter);
    filter(QString());
}

void HelpDialog::filter(const QString &query)
{
    const QStringList words = query.toCaseFolded().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    int first = -1;
    for (int row = 0; row < m_topics->count(); ++row) {
        QListWidgetItem *item = m_topics->item(row);
        const QString &haystack = m_haystack.at(item->data(Qt::UserRole).toInt());
        bool match = true;
        for (const QString &word : words)
            match = match && haystack.contains(word);
        item->setHidden(!match);
        if (match && first < 0)
            first = row;
    }
    if (first < 0) {
        m_topics->setCurrentItem(nullptr);
        m_text->setHtml(QStringLiteral("<p><i>%1</i></p>").arg(tr("一致する項目はありません").toHtmlEscaped()));
    } else if (!m_topics->currentItem() || m_topics->currentItem()->isHidden()) {
        m_topics->setCurrentRow(first);
    }
}
