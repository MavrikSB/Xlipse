// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.util.BitSet;
import java.util.HashMap;
import java.util.Map;

final class MacKeyMap {
    static final int HID_RETURN = 0x28;
    static final int HID_ESCAPE = 0x29;
    static final int HID_BACKSPACE = 0x2A;
    static final int HID_TAB = 0x2B;
    static final int HID_SPACE = 0x2C;
    static final int HID_CAPS_LOCK = 0x39;
    static final int HID_SYSRQ = 0x46;
    static final int HID_SCROLL_LOCK = 0x47;
    static final int HID_PAUSE = 0x48;
    static final int HID_INSERT = 0x49;
    static final int HID_HOME = 0x4A;
    static final int HID_PGUP = 0x4B;
    static final int HID_DELETE = 0x4C;
    static final int HID_END = 0x4D;
    static final int HID_PGDN = 0x4E;
    static final int HID_RIGHT = 0x4F;
    static final int HID_LEFT = 0x50;
    static final int HID_DOWN = 0x51;
    static final int HID_UP = 0x52;
    static final int HID_NUM_LOCK = 0x53;
    static final int HID_KP_DIVIDE = 0x54;
    static final int HID_KP_MULTIPLY = 0x55;
    static final int HID_KP_SUBTRACT = 0x56;
    static final int HID_KP_ADD = 0x57;
    static final int HID_KP_1 = 0x59;
    static final int HID_KP_0 = 0x62;
    static final int HID_KP_DOT = 0x63;
    static final int HID_NON_US_BACKSLASH = 0x64;
    static final int HID_MENU = 0x65;
    static final int HID_KP_EQUALS = 0x67;
    static final int HID_F13 = 0x68;
    static final int HID_KP_COMMA = 0x85;
    static final int HID_JIS_RO = 0x87;
    static final int HID_JIS_KANA_HIRAGANA = 0x88;
    static final int HID_JIS_YEN = 0x89;
    static final int HID_JIS_HENKAN = 0x8A;
    static final int HID_JIS_MUHENKAN = 0x8B;
    static final int HID_LANG1_KANA = 0x90;
    static final int HID_LANG2_EISU = 0x91;
    static final int HID_LCTRL = 0xE0;
    static final int HID_LSHIFT = 0xE1;
    static final int HID_LALT = 0xE2;
    static final int HID_LGUI = 0xE3;
    static final int HID_RCTRL = 0xE4;
    static final int HID_RSHIFT = 0xE5;
    static final int HID_RALT = 0xE6;
    static final int HID_RGUI = 0xE7;

    private MacKeyMap() { }

    static boolean isModifier(int usage) {
        return usage >= HID_LCTRL && usage <= HID_RGUI;
    }

    static final class HeldKeys {
        private final Map<Integer, BitSet> devices = new HashMap<>();

        boolean get(int usage) {
            for (BitSet keys : devices.values()) if (keys.get(usage)) return true;
            return false;
        }

        boolean isEmpty() {
            return devices.isEmpty();
        }

        boolean hasModifier() {
            for (BitSet keys : devices.values()) if (keys.nextSetBit(HID_LCTRL) >= 0) return true;
            return false;
        }

        boolean pressedBy(int device, int usage) {
            BitSet keys = devices.get(device);
            return keys != null && keys.get(usage);
        }

        boolean pressOrRepeat(int device, int usage) {
            if (pressedBy(device, usage)) return !isModifier(usage) && usage != HID_CAPS_LOCK;
            return press(device, usage);
        }

        boolean press(int device, int usage) {
            boolean first = !get(usage);
            devices.computeIfAbsent(device, ignored -> new BitSet()).set(usage);
            return first;
        }

        boolean release(int device, int usage) {
            BitSet keys = devices.get(device);
            if (keys == null || !keys.get(usage)) return false;
            keys.clear(usage);
            if (keys.isEmpty()) devices.remove(device);
            return !get(usage);
        }

        BitSet removeDevice(int device) {
            BitSet released = devices.remove(device);
            if (released == null) return new BitSet();
            for (BitSet remaining : devices.values()) released.andNot(remaining);
            return released;
        }

        static boolean consumesLatch(BitSet released) {
            for (int key = released.nextSetBit(0); key >= 0; key = released.nextSetBit(key + 1))
                if (!isModifier(key)) return true;
            return false;
        }

        void clear(int usage) {
            devices.values().removeIf(keys -> {
                keys.clear(usage);
                return keys.isEmpty();
            });
        }

        void takeKeyboardsHolding(HeldKeys from, int key, int orKey) {
            from.devices.entrySet().removeIf(held -> {
                BitSet keys = held.getValue();
                if (!keys.get(key) && !keys.get(orKey)) return false;
                keys.stream().forEach(usage -> press(held.getKey(), usage));
                return true;
            });
        }

        void drain(java.util.function.BiConsumer<Integer, Integer> each) {
            Map<Integer, BitSet> held = new HashMap<>(devices);
            devices.clear();
            held.forEach((device, keys) -> keys.stream().forEach(key -> each.accept(device, key)));
        }

        BitSet clear() {
            BitSet released = new BitSet();
            for (BitSet keys : devices.values()) released.or(keys);
            devices.clear();
            return released;
        }
    }

    private static boolean canType(int c) {
        return c == '\r' || c == '\n' || c == '\t' ||
                (Character.isBmpCodePoint(c) && !Character.isSurrogate((char) c) && !Character.isISOControl(c));
    }

    static boolean canTypeShortcut(CharSequence text) {
        return text.length() == 1 && text.charAt(0) < 128 && charKey(text.charAt(0)) != 0;
    }

    static boolean canTypeKeys(CharSequence text) {
        for (int i = 0; i < text.length(); i++)
            if (charKey(text.charAt(i)) == 0) return false;
        return true;
    }

    static boolean canTypeText(CharSequence text) {
        for (int i = 0; i < text.length(); i++)
            if (!canType(text.charAt(i))) return false;
        return true;
    }

    static int[] textKeys(int c) {
        if (!canType(c)) return null;
        if (c == '\n' || c == '\r') return new int[]{HID_RETURN, -HID_RETURN};
        if (c == '\t') return new int[]{HID_TAB, -HID_TAB};
        int[] keys = new int[10];
        int i = 0;
        keys[i++] = HID_LALT;
        for (int shift = 12; shift >= 0; shift -= 4) {
            int usage = charKey(Character.forDigit((c >>> shift) & 15, 16));
            keys[i++] = usage;
            keys[i++] = -usage;
        }
        keys[i] = -HID_LALT;
        return keys;
    }

    static int swapAltCmdUsage(int usage) {
        switch (usage) {
            case HID_LALT: return HID_LGUI;
            case HID_LGUI: return HID_LALT;
            case HID_RALT: return HID_RGUI;
            case HID_RGUI: return HID_RALT;
            default: return usage;
        }
    }

    static int androidKeyCodeToHid(int code) {
        if (code >= 29 && code <= 54) return 0x04 + (code - 29);
        if (code >= 8 && code <= 16) return 0x1E + (code - 8);
        if (code >= 131 && code <= 142) return 0x3A + (code - 131);
        if (code >= 326 && code <= 337) return HID_F13 + (code - 326);
        if (code >= 145 && code <= 153) return HID_KP_1 + (code - 145);

        switch (code) {
            case 7: return 0x27;
            case 66:
            case 160: return HID_RETURN;
            case 111: return HID_ESCAPE;
            case 67: return HID_BACKSPACE;
            case 112: return HID_DELETE;
            case 61: return HID_TAB;
            case 62: return HID_SPACE;
            case 69: return 0x2D;
            case 70: return 0x2E;
            case 71: return 0x2F;
            case 72: return 0x30;
            case 73: return 0x31;
            case 74: return 0x33;
            case 75: return 0x34;
            case 68: return 0x35;
            case 55: return 0x36;
            case 56: return 0x37;
            case 76: return 0x38;
            case 115: return HID_CAPS_LOCK;
            case 22: return HID_RIGHT;
            case 21: return HID_LEFT;
            case 20: return HID_DOWN;
            case 19: return HID_UP;
            case 122: return HID_HOME;
            case 92: return HID_PGUP;
            case 123: return HID_END;
            case 93: return HID_PGDN;
            case 124: return HID_INSERT;
            case 120: return HID_SYSRQ;
            case 116: return HID_SCROLL_LOCK;
            case 121: return HID_PAUSE;
            case 82: return HID_MENU;
            case 143: return HID_NUM_LOCK;
            case 144: return HID_KP_0;
            case 154: return HID_KP_DIVIDE;
            case 155: return HID_KP_MULTIPLY;
            case 156: return HID_KP_SUBTRACT;
            case 157: return HID_KP_ADD;
            case 158: return HID_KP_DOT;
            case 159: return HID_KP_COMMA;
            case 161: return HID_KP_EQUALS;
            case 113: return HID_LCTRL;
            case 59: return HID_LSHIFT;
            case 57: return HID_LALT;
            case 117: return HID_LGUI;
            case 114: return HID_RCTRL;
            case 60: return HID_RSHIFT;
            case 58: return HID_RALT;
            case 118: return HID_RGUI;
            case 217: return HID_JIS_RO;
            case 215: return HID_JIS_KANA_HIRAGANA;
            case 216: return HID_JIS_YEN;
            case 214:
            case 218: return HID_LANG1_KANA;
            case 213:
            case 212: return HID_LANG2_EISU;
            case 211: return 0x35;
            default: return 0;
        }
    }

    static int scanCodeToHid(int scanCode) {
        if (scanCode >= 183 && scanCode <= 194) return HID_F13 + (scanCode - 183);
        switch (scanCode) {
            case 86: return HID_NON_US_BACKSLASH;
            case 89: return HID_JIS_RO;
            case 92: return HID_JIS_HENKAN;
            case 93: return HID_JIS_KANA_HIRAGANA;
            case 94: return HID_JIS_MUHENKAN;
            case 124: return HID_JIS_YEN;
            case 122: return HID_LANG1_KANA;
            case 123: return HID_LANG2_EISU;
            case 127: return HID_MENU;
            case 99: return HID_SYSRQ;
            case 58: return HID_CAPS_LOCK;
            case 70: return HID_SCROLL_LOCK;
            case 119: return HID_PAUSE;
            case 110: return HID_INSERT;
            default: return 0;
        }
    }

    private static final int SHIFT = 1 << 16;

    private static final String CYRILLIC = "абвгдеёжзийклмнопрстуфхцчшщъыьэюя";
    private static final int[] CYRILLIC_KEY = {
        0x09, 0x36, 0x07, 0x18, 0x0F, 0x17, 0x35, 0x33, 0x13, 0x05,
        0x14, 0x15, 0x0E, 0x19, 0x1C, 0x0D, 0x0A, 0x0B, 0x06, 0x11,
        0x08, 0x04, 0x2F, 0x1A, 0x1B, 0x0C, 0x12, 0x30, 0x16, 0x10,
        0x34, 0x37, 0x1D,
    };

    static int charKey(CharSequence text, int index) {
        char c = text.charAt(index);
        if (c == '\n' && index > 0 && text.charAt(index - 1) == '\r') return 0;
        return charKey(c);
    }

    static int charUsage(int key) {
        return key & 0xFFFF;
    }

    static boolean charShifted(int key) {
        return (key & SHIFT) != 0;
    }

    static int charKey(char c) {
        if (c == '\n' || c == '\r') return HID_RETURN;
        if (c == '\t') return HID_TAB;
        if (c == ' ') return HID_SPACE;
        if (c >= 'a' && c <= 'z') return 0x04 + (c - 'a');
        if (c >= 'A' && c <= 'Z') return (0x04 + (c - 'A')) | SHIFT;
        if (c >= '1' && c <= '9') return 0x1E + (c - '1');
        if (c == '0') return 0x27;
        if (c == '№') return 0x20 | SHIFT;
        int i = CYRILLIC.indexOf(Character.toLowerCase(c));
        if (i >= 0) return CYRILLIC_KEY[i] | (Character.toUpperCase(c) == c ? SHIFT : 0);
        switch (c) {
            case '!': return 0x1E | SHIFT;
            case '@': return 0x1F | SHIFT;
            case '#': return 0x20 | SHIFT;
            case '$': return 0x21 | SHIFT;
            case '%': return 0x22 | SHIFT;
            case '^': return 0x23 | SHIFT;
            case '&': return 0x24 | SHIFT;
            case '*': return 0x25 | SHIFT;
            case '(': return 0x26 | SHIFT;
            case ')': return 0x27 | SHIFT;
            case '-': return 0x2D;
            case '_': return 0x2D | SHIFT;
            case '=': return 0x2E;
            case '+': return 0x2E | SHIFT;
            case '[': return 0x2F;
            case '{': return 0x2F | SHIFT;
            case ']': return 0x30;
            case '}': return 0x30 | SHIFT;
            case '\\': return 0x31;
            case '|': return 0x31 | SHIFT;
            case ';': return 0x33;
            case ':': return 0x33 | SHIFT;
            case '\'': return 0x34;
            case '"': return 0x34 | SHIFT;
            case '`': return 0x35;
            case '~': return 0x35 | SHIFT;
            case ',': return 0x36;
            case '<': return 0x36 | SHIFT;
            case '.': return 0x37;
            case '>': return 0x37 | SHIFT;
            case '/': return 0x38;
            case '?': return 0x38 | SHIFT;
            default: return 0;
        }
    }
}
