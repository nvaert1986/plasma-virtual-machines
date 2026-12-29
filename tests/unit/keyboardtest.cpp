// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "keyboard/keyboardlayouts.h"
#include "keyboard/texttyper.h"
#include "lifecycle/guestcontrol.h"
#include "qmp/qmpclient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <linux/input-event-codes.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

namespace
{

/// A QEMU that writes down the keys. What it wrote outlives the connection.
struct Keyboard {
    /// `+42` for the scan code of a key that goes down and `-42` for one that comes up.
    QStringList moves;
    /// The command with this number is refused, counted from 1.
    int refused = 0;
    int commands = 0;
};

class KeyboardTransport : public QmpTransport
{
public:
    explicit KeyboardTransport(Keyboard *keyboard)
        : m_keyboard(keyboard)
        , m_answer(R"({"QMP": {"version": {"qemu": {"micro": 4, "minor": 1, "major": 11}, "package": ""}, "capabilities": []}})"
                   "\n")
    {
    }

    Status send(QByteArrayView data, std::span<const int> /*descriptors*/, int /*timeoutMs*/) override
    {
        const QJsonObject command = QJsonDocument::fromJson(data.toByteArray()).object();
        const QByteArray id = QByteArray::number(command.value("id"_L1).toInteger());
        if (command.value("execute"_L1) != "input-send-event"_L1) {
            m_answer += "{\"return\": {}, \"id\": " + id + "}\n";
            return {};
        }
        if (++m_keyboard->commands == m_keyboard->refused) {
            m_answer += "{\"error\": {\"class\": \"GenericError\", \"desc\": \"no\"}, \"id\": " + id + "}\n";
            return {};
        }
        const QJsonArray events = command.value("arguments"_L1).toObject().value("events"_L1).toArray();
        for (const QJsonValue &event : events) {
            const QJsonObject key = event.toObject().value("data"_L1).toObject();
            m_keyboard->moves.append((key.value("down"_L1).toBool() ? u"+"_s : u"-"_s)
                                     + QString::number(key.value("key"_L1).toObject().value("data"_L1).toInt()));
        }
        m_answer += "{\"return\": {}, \"id\": " + id + "}\n";
        return {};
    }

    Result<ReadResult> receive(int /*timeoutMs*/) override
    {
        return ReadResult{.state = ReadState::Data, .data = std::exchange(m_answer, {})};
    }

private:
    Keyboard *m_keyboard;
    QByteArray m_answer;
};

KeyPress plain(uint key)
{
    return {.key = key};
}
KeyPress shifted(uint key)
{
    return {.key = key, .shift = true};
}
KeyPress altGr(uint key)
{
    return {.key = key, .altGr = true};
}

} // namespace

class KeyboardTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void readsLayouts()
    {
        const QList<KeyboardLayout> layouts = KeyboardLayouts::parse(
            "! model\n  pc105           Generic 105-key PC\n\n"
            "! layout\n  us              English (US)\n  custom          A user-defined custom Layout\n  de              German\n\n"
            "! variant\n  intl            us: English (US, intl., with dead keys)\n  broken          no colon here\n  bad(name        us: Bad\n\n"
            "! option\n  grp             Switching to another layout\n");
        QCOMPARE(layouts,
                 (QList<KeyboardLayout>{{u"us"_s, u"English (US)"_s}, {u"us(intl)"_s, u"English (US, intl., with dead keys)"_s}, {u"de"_s, u"German"_s}}));
        QVERIFY(KeyboardLayouts::parse("").isEmpty());
        QVERIFY(KeyboardLayouts::parse("! layout\n\n \nx\n").isEmpty());
    }

    void knowsIds()
    {
        for (const auto &id : {u"us"_s, u"us(intl)"_s, u"de(nodeadkeys)"_s, u"jp(OADG109A)"_s, u"gb"_s}) {
            QVERIFY2(KeyboardLayouts::isId(id), qPrintable(id));
        }
        for (const auto &id : {u""_s, u"US"_s, u"us()"_s, u"us(intl"_s, u"us intl"_s, u"../us"_s, u"us\n"_s, u"us(a/b)"_s, u"us,de"_s}) {
            QVERIFY2(!KeyboardLayouts::isId(id), qPrintable(id));
        }
        QVERIFY(KeyboardLayouts::isId(KeyboardLayouts::ofThisComputer()));
    }

    void everyLayoutOfThisComputerWorks()
    {
        const QList<KeyboardLayout> layouts = KeyboardLayouts::all();
        if (layouts.isEmpty()) {
            QSKIP("xkeyboard-config is not installed");
        }
        int number = 0;
        for (const KeyboardLayout &layout : layouts) {
            // There are hundreds; each tenth, and the common ones below, say enough.
            if (number++ % 10 == 0) {
                const Result<TextTyper> typer = TextTyper::forLayout(layout.id);
                QVERIFY2(typer.has_value(), qPrintable(layout.id));
                QCOMPARE(typer->keysFor(u"\n\t"_s).presses, (QList<KeyPress>{plain(KEY_ENTER), plain(KEY_TAB)}));
            }
        }
    }

    void makesKeys_data()
    {
        QTest::addColumn<QString>("layout");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QList<KeyPress>>("keys");

        QTest::newRow("letters") << u"us"_s << u"aZ 1!"_s << QList<KeyPress>{plain(KEY_A), shifted(KEY_Z), plain(KEY_SPACE), plain(KEY_1), shifted(KEY_1)};
        QTest::newRow("path") << u"us"_s << u"C:\\"_s << QList<KeyPress>{shifted(KEY_C), shifted(KEY_SEMICOLON), plain(KEY_BACKSLASH)};
        QTest::newRow("line ends") << u"us"_s << u"a\r\nb\rc"_s
                                   << QList<KeyPress>{plain(KEY_A), plain(KEY_ENTER), plain(KEY_B), plain(KEY_ENTER), plain(KEY_C)};
        // Y and Z change places, and @ needs AltGr.
        QTest::newRow("German") << u"de"_s << u"zy@ß"_s << QList<KeyPress>{plain(KEY_Y), plain(KEY_Z), altGr(KEY_Q), plain(KEY_MINUS)};
        QTest::newRow("French") << u"fr"_s << u"a1é"_s << QList<KeyPress>{plain(KEY_Q), shifted(KEY_1), plain(KEY_2)};
        QTest::newRow("British") << u"gb"_s << u"\"@#"_s << QList<KeyPress>{shifted(KEY_2), shifted(KEY_APOSTROPHE), plain(KEY_BACKSLASH)};
        // With the space bar and not with AltGr, which makes another character in Microsoft Windows.
        QTest::newRow("dead keys alone") << u"us(intl)"_s << u"it's"_s
                                         << QList<KeyPress>{plain(KEY_I), plain(KEY_T), plain(KEY_APOSTROPHE), plain(KEY_SPACE), plain(KEY_S)};
        QTest::newRow("dead keys") << u"us(intl)"_s << u"éÜ"_s << QList<KeyPress>{plain(KEY_APOSTROPHE), plain(KEY_E), shifted(KEY_APOSTROPHE), shifted(KEY_U)};
        // Also when it comes as a letter and an accent.
        QTest::newRow("composed") << u"us(intl)"_s << QString(u"e"_s + QChar(0x301)) << QList<KeyPress>{plain(KEY_APOSTROPHE), plain(KEY_E)};
        QTest::newRow("euro") << u"us(intl)"_s << u"€"_s << QList<KeyPress>{altGr(KEY_5)};
    }
    void makesKeys()
    {
        QFETCH(const QString, layout);
        QFETCH(const QString, text);
        QFETCH(const QList<KeyPress>, keys);
        const Result<TextTyper> typer = TextTyper::forLayout(layout);
        QVERIFY(typer.has_value());
        const TextTyper::Keys made = typer->keysFor(text);
        QCOMPARE(made.missing, QStringList());
        QCOMPARE(made.presses, keys);
    }

    void namesWhatIsMissing()
    {
        const Result<TextTyper> typer = TextTyper::forLayout(u"us"_s);
        QVERIFY(typer.has_value());
        QCOMPARE(typer->keysFor(u"naïve €5 é ï 😀\a"_s).missing, (QStringList{u"ï"_s, u"€"_s, u"é"_s, u"😀"_s, u"\a"_s}));
        // On a US keyboard the right Alt key is a second Alt. A key press with it would open a menu.
        for (const KeyPress &press : typer->keysFor(u"abc[]{}'\"~`^%$#@!"_s).presses) {
            QVERIFY(!press.altGr);
        }
    }

    void refusesUnknownLayouts()
    {
        QCOMPARE(TextTyper::forLayout(u"zz"_s).error().code, ErrorCode::NotFound);
        QCOMPARE(TextTyper::forLayout(u"us(no-such-variant)"_s).error().code, ErrorCode::NotFound);
        QCOMPARE(TextTyper::forLayout(u"../../etc"_s).error().code, ErrorCode::Usage);
    }

    void sendsKeys()
    {
        Keyboard keyboard;
        Result<QmpClient> client = QmpClient::overTransport(std::make_unique<KeyboardTransport>(&keyboard));
        QVERIFY(client.has_value());
        QVERIFY(GuestControl::typeKeys(*client, {plain(KEY_A), shifted(KEY_B), altGr(KEY_Q)}, 0).has_value());
        // A modifier goes down before the key and comes up after it. 184 is the right Alt key.
        QCOMPARE(keyboard.moves.join(u' '), u"+30 -30 +42 +48 -48 -42 +184 +16 -16 -184"_s);
    }

    void stopsWithoutKeysDown()
    {
        Keyboard keyboard;
        Result<QmpClient> client = QmpClient::overTransport(std::make_unique<KeyboardTransport>(&keyboard));
        QVERIFY(client.has_value());
        const auto afterTwoCommands = [&keyboard] {
            return keyboard.commands >= 2;
        };
        QCOMPARE(GuestControl::typeKeys(*client, {plain(KEY_A), plain(KEY_B)}, 0, afterTwoCommands).error().code, ErrorCode::Cancelled);
        QCOMPARE(keyboard.moves.join(u' '), u"+30 -30"_s);

        // The release is refused once, so it is sent again.
        keyboard = Keyboard{.moves = {}, .refused = 2};
        QVERIFY(!GuestControl::typeKeys(*client, {shifted(KEY_A), plain(KEY_B)}, 0).has_value());
        QCOMPARE(keyboard.moves.join(u' '), u"+42 +30 -30 -42"_s);
    }
};

QTEST_GUILESS_MAIN(KeyboardTest)
#include "keyboardtest.moc"
