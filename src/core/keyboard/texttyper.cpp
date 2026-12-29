// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "keyboard/texttyper.h"

#include "keyboard/keyboardlayouts.h"

#include <KLocalizedString>

#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

template<auto Function>
struct Deleter {
    template<typename T>
    void operator()(T *object) const
    {
        Function(object);
    }
};
using Context = std::unique_ptr<xkb_context, Deleter<&xkb_context_unref>>;
using Keymap = std::unique_ptr<xkb_keymap, Deleter<&xkb_keymap_unref>>;

/// Xkb counts keys from 8, for reasons of X11.
constexpr xkb_keycode_t XkbOffset = 8;

/// The keys that make characters, on any PC keyboard. Not those of the numeric part: Num Lock changes them.
constexpr std::array CharacterKeys = [] {
    std::array<uint, KEY_SLASH - KEY_1 + 1 + 4> keys{};
    std::size_t count = 0;
    for (uint key = KEY_1; key <= KEY_SLASH; ++key) {
        keys[count++] = key;
    }
    for (const uint key : std::initializer_list<uint>{KEY_SPACE, KEY_102ND, KEY_RO, KEY_YEN}) {
        keys[count++] = key;
    }
    return keys;
}();

struct DeadKey {
    xkb_keysym_t symbol;
    /// The accent as Unicode adds it to a letter.
    char32_t combining;
    /// What the key makes together with the space bar, when it is a character of its own.
    char32_t alone;
};
constexpr std::array DeadKeys{
    DeadKey{XKB_KEY_dead_grave, 0x300, U'`'},
    DeadKey{XKB_KEY_dead_acute, 0x301, U'\''},
    DeadKey{XKB_KEY_dead_circumflex, 0x302, U'^'},
    DeadKey{XKB_KEY_dead_tilde, 0x303, U'~'},
    DeadKey{XKB_KEY_dead_macron, 0x304, 0},
    DeadKey{XKB_KEY_dead_breve, 0x306, 0},
    DeadKey{XKB_KEY_dead_abovedot, 0x307, 0},
    DeadKey{XKB_KEY_dead_diaeresis, 0x308, U'"'},
    DeadKey{XKB_KEY_dead_abovering, 0x30a, 0},
    DeadKey{XKB_KEY_dead_doubleacute, 0x30b, 0},
    DeadKey{XKB_KEY_dead_caron, 0x30c, 0},
    DeadKey{XKB_KEY_dead_cedilla, 0x327, 0},
    DeadKey{XKB_KEY_dead_ogonek, 0x328, 0},
};

/// Which way to make a character is the best: the lowest number. AltGr comes last, because layouts of the
/// same name differ most in it between Linux and Microsoft Windows.
int cost(const QList<KeyPress> &keys)
{
    return static_cast<int>(keys.size()) - 1 + (std::ranges::any_of(keys, &KeyPress::altGr) ? 2 : 0);
}

class LayoutReader
{
public:
    explicit LayoutReader(xkb_keymap *keymap)
        : m_keymap(keymap)
        , m_shift(maskOf(XKB_MOD_NAME_SHIFT))
        , m_levelThree(hasAltGr() ? maskOf("Mod5") : 0)
    {
    }

    /// Calls @p found for each key and modifiers with the character or accent that they make.
    template<typename Function>
    void read(Function found) const
    {
        for (const uint key : CharacterKeys) {
            const xkb_keycode_t code = key + XkbOffset;
            const xkb_level_index_t levels = xkb_keymap_num_levels_for_key(m_keymap, code, 0);
            for (xkb_level_index_t level = 0; level < levels; ++level) {
                const xkb_keysym_t *symbols = nullptr;
                if (xkb_keymap_key_get_syms_by_level(m_keymap, code, 0, level, &symbols) != 1) {
                    continue;
                }
                if (const std::optional<KeyPress> press = pressFor(key, level)) {
                    found(*press, symbols[0]);
                }
            }
        }
    }

private:
    xkb_mod_mask_t maskOf(const char *name) const
    {
        const xkb_mod_index_t index = xkb_keymap_mod_get_index(m_keymap, name);
        return index < 32 ? xkb_mod_mask_t{1} << index : 0;
    }

    /// Whether the right Alt key of this layout chooses other characters. On a US keyboard it is a second Alt.
    bool hasAltGr() const
    {
        const xkb_keysym_t *symbols = nullptr;
        return xkb_keymap_key_get_syms_by_level(m_keymap, KEY_RIGHTALT + XkbOffset, 0, 0, &symbols) == 1 && symbols[0] == XKB_KEY_ISO_Level3_Shift;
    }

    /// The way to reach a level of a key with Shift and AltGr only, or nothing. Caps Lock and the like stay out of it.
    std::optional<KeyPress> pressFor(uint key, xkb_level_index_t level) const
    {
        std::array<xkb_mod_mask_t, 16> masks{};
        const std::size_t count = xkb_keymap_key_get_mods_for_level(m_keymap, key + XkbOffset, 0, level, masks.data(), masks.size());
        std::optional<KeyPress> best;
        for (std::size_t i = 0; i < std::min(count, masks.size()); ++i) {
            const xkb_mod_mask_t mask = masks.at(i);
            if ((mask & ~(m_shift | m_levelThree)) != 0) {
                continue;
            }
            const KeyPress press{.key = key, .shift = (mask & m_shift) != 0, .altGr = m_levelThree != 0 && (mask & m_levelThree) != 0};
            if (!best || cost({press}) < cost({*best})) {
                best = press;
            }
        }
        return best;
    }

    xkb_keymap *m_keymap;
    xkb_mod_mask_t m_shift;
    xkb_mod_mask_t m_levelThree;
};

/// The character of a letter with an accent, or 0 when Unicode has none.
char32_t composed(char32_t letter, char32_t accent)
{
    const std::array<char32_t, 2> parts{letter, accent};
    const QList<uint> result = QString::fromUcs4(parts.data(), 2).normalized(QString::NormalizationForm_C).toUcs4();
    return result.size() == 1 ? result.first() : 0;
}

} // namespace

Result<TextTyper> TextTyper::forLayout(const QString &layoutId)
{
    if (!KeyboardLayouts::isId(layoutId)) {
        return fail(ErrorCode::Usage, i18n("\"%1\" is not a keyboard layout. Use names such as us, de or us(intl).", layoutId));
    }
    const qsizetype bracket = layoutId.indexOf(u'(');
    const QByteArray layout = (bracket < 0 ? layoutId : layoutId.first(bracket)).toLatin1();
    const QByteArray variant = bracket < 0 ? QByteArray() : layoutId.sliced(bracket + 1).chopped(1).toLatin1();

    // The rules of the user or their environment do not matter for the guest.
    const Context context(xkb_context_new(XKB_CONTEXT_NO_ENVIRONMENT_NAMES));
    if (!context) {
        return fail(ErrorCode::Io, i18n("The keyboard layouts of this computer cannot be read."));
    }
    // A layout that does not exist is an answer here and not a fault to write to the log.
    xkb_context_set_log_level(context.get(), XKB_LOG_LEVEL_CRITICAL);
    const xkb_rule_names names{.rules = "evdev", .model = "pc105", .layout = layout.constData(), .variant = variant.constData(), .options = ""};
    const Keymap keymap(xkb_keymap_new_from_names(context.get(), &names, XKB_KEYMAP_COMPILE_NO_FLAGS));
    if (!keymap) {
        return fail(ErrorCode::NotFound, i18n("This computer has no keyboard layout \"%1\".", layoutId));
    }

    TextTyper typer;
    QHash<char32_t, QList<KeyPress>> &characters = typer.m_characters;
    const auto offer = [&characters](char32_t character, const QList<KeyPress> &keys) {
        const auto known = characters.constFind(character);
        if (known == characters.constEnd() || cost(keys) < cost(*known)) {
            characters.insert(character, keys);
        }
    };
    QHash<xkb_keysym_t, KeyPress> dead;
    LayoutReader(keymap.get()).read([&offer, &dead](const KeyPress &press, xkb_keysym_t symbol) {
        if (std::ranges::contains(DeadKeys, symbol, &DeadKey::symbol)) {
            const auto known = dead.constFind(symbol);
            if (known == dead.constEnd() || cost({press}) < cost({*known})) {
                dead.insert(symbol, press);
            }
        } else if (const char32_t character = xkb_keysym_to_utf32(symbol); character >= U' ' && character != 0x7f) {
            offer(character, {press});
        }
    });

    // With the letters that one key makes, and not with those that this adds.
    const QHash<char32_t, QList<KeyPress>> plain = characters;
    for (const DeadKey &accent : DeadKeys) {
        const auto key = dead.constFind(accent.symbol);
        if (key == dead.constEnd()) {
            continue;
        }
        if (accent.alone != 0) {
            offer(accent.alone, {*key, KeyPress{.key = KEY_SPACE}});
        }
        for (const auto &[letter, keys] : plain.asKeyValueRange()) {
            if (const char32_t character = QChar::isLetter(letter) ? composed(letter, accent.combining) : 0; character != 0) {
                offer(character, QList<KeyPress>{*key} + keys);
            }
        }
    }
    characters.insert(U'\n', {KeyPress{.key = KEY_ENTER}});
    characters.insert(U'\t', {KeyPress{.key = KEY_TAB}});
    return typer;
}

TextTyper::Keys TextTyper::keysFor(const QString &text) const
{
    Keys result;
    QString plain = text.normalized(QString::NormalizationForm_C);
    plain.replace(u"\r\n"_s, u"\n"_s);
    plain.replace(u'\r', u'\n');
    const QList<uint> characters = plain.toUcs4();
    for (const char32_t character : characters) {
        const auto found = m_characters.constFind(character);
        if (found != m_characters.constEnd()) {
            result.presses += *found;
        } else if (const QString shown = QString::fromUcs4(&character, 1); !result.missing.contains(shown)) {
            result.missing.append(shown);
        }
    }
    return result;
}

} // namespace PlasmaVm
