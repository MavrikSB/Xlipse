// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel

import android.content.Context
import android.content.SharedPreferences
import androidx.compose.runtime.Composable
import dev.idroid.panel.ui.ChoiceItem
import dev.idroid.panel.ui.Hue
import dev.idroid.panel.ui.Item
import dev.idroid.panel.ui.Mark
import dev.idroid.panel.ui.Option
import dev.idroid.panel.ui.RowItem
import dev.idroid.panel.ui.Section
import dev.idroid.panel.ui.Signs
import dev.idroid.panel.ui.SwitchItem
import dev.idroid.panel.ui.Tile

internal enum class Pages(val icon: Tile, val make: (SettingsActivity) -> SettingsPage) {
    MAIN(Tile(Signs.Power, Hue.Red), ::MainPage),
    DEVICE(Tile(Signs.Phone, Hue.Blue), ::DevicePage),
    MAC_DESKTOP(Tile(Signs.Computer, Hue.Slate), ::MacDesktopPage),
    MAC_SETUP(Tile(Signs.Computer, Hue.Slate), ::MacSetupPage),
    DISPLAY(Tile(Signs.Sun, Hue.Blue), ::DisplayPage),
    CONTROLS(Tile(Signs.Hand, Hue.Indigo), ::ControlsPage),
    APPS(Tile(Signs.Apps, Hue.Purple), ::AppsPage),
    HARDWARE(Tile(Signs.Camera, Hue.Green), ::HardwarePage),
    PACKAGES(Tile(Signs.Box, Hue.Orange), ::PackagesPage),
    LANGUAGE(Tile(Signs.Globe, Hue.Teal), ::LanguagePage),
    SUPPORT(Tile(Signs.Speech, Hue.Orange), ::SupportPage),
    ABOUT(Tile(Signs.Info, Hue.Grey), ::AboutPage),
    LICENSES(Tile(Signs.File, Hue.Grey), ::LicensesPage),
    LICENSE(Tile(Signs.File, Hue.Grey), { TextPage(it, R.string.licenses_gpl, "LICENSE") }),
    NOTICES(Tile(Signs.File, Hue.Grey), { TextPage(it, R.string.licenses_notices, "NOTICES.txt") }),
}

internal abstract class SettingsPage(protected val a: SettingsActivity) {
    val sources = HashMap<String, Int>()

    protected val device: Device get() = Device.current(a)
    protected val panel: SharedPreferences get() = a.getSharedPreferences("panel", Context.MODE_PRIVATE)

    abstract val title: Int

    open val available: Boolean get() = true

    abstract fun sections(): List<Section>

    @Composable
    open fun Header() = Unit

    open fun shown() = Unit

    open fun left() = Unit

    open fun settle() = Unit

    open fun answered(request: Int, permission: String, granted: Boolean) = Unit

    protected fun text(id: Int, vararg args: Any): String = a.getString(id, *args).also { sources[it] = id }

    protected fun words(id: Int): String = device.words(a.getString(id)).toString().also { sources[it] = id }

    protected fun switch(
        title: Int, key: String, unset: Boolean = false, keywords: String = "", then: () -> Unit = {},
    ): Item = SwitchItem(text(title), panel.getBoolean(key, unset), keywords) {
        panel.edit().putBoolean(key, it).apply()
        then()
        a.changed()
    }

    protected fun action(
        title: Int, keywords: String = "", danger: Boolean = false, enabled: Boolean = true, onClick: () -> Unit,
    ): Item = RowItem(
        text(title), action = true, danger = danger, enabled = enabled, keywords = keywords, onClick = onClick,
    )

    protected fun link(title: Int, value: String? = null, keywords: String = "", onClick: () -> Unit): Item =
        RowItem(text(title), mark = Mark.NEXT, value = value, keywords = keywords, onClick = onClick)

    protected fun privilege(tier: HostPrivilege.Tier): Item {
        val modes = HostPrivilege.Mode.entries
        fun name(mode: HostPrivilege.Mode) = text(when (mode) {
            HostPrivilege.Mode.OFF -> R.string.settings_priv_mode_off
            HostPrivilege.Mode.AUTO -> R.string.settings_priv_mode_auto
            HostPrivilege.Mode.SHIZUKU -> R.string.settings_priv_mode_shizuku
            HostPrivilege.Mode.ROOT -> R.string.settings_priv_mode_root
        })
        val now = HostPrivilege.getMode(a)
        return ChoiceItem(
            text(R.string.settings_privilege),
            when (tier) {
                HostPrivilege.Tier.DIRECT_ROOT -> text(R.string.settings_priv_status_root)
                HostPrivilege.Tier.SHIZUKU_ROOT -> text(R.string.settings_priv_status_shizuku_root)
                HostPrivilege.Tier.SHIZUKU_ADB -> text(R.string.settings_priv_status_shizuku_adb)
                HostPrivilege.Tier.NONE -> when {
                    now == HostPrivilege.Mode.OFF -> name(now)
                    now == HostPrivilege.Mode.ROOT && !HostPrivilege.hasSuBinary() -> text(R.string.settings_priv_root_off)
                    now == HostPrivilege.Mode.ROOT -> a.getString(R.string.settings_priv_status_waiting, name(now))
                    HostPrivilege.isShizukuRunning() && !HostPrivilege.isShizukuGranted() ->
                        text(R.string.settings_priv_shizuku_denied)
                    !HostPrivilege.isShizukuRunning() -> text(R.string.settings_priv_shizuku_off)
                    else -> a.getString(R.string.settings_priv_status_waiting, name(now))
                }
            },
            { modes.map { Option(name(it)) } }, now.ordinal,
            again = true,
            keywords = "adb wi-fi 权限 提权",
        ) {
            KeyboardCapture.bridgeChosen(a)
            HostPrivilege.setMode(a, modes[it], true)
            a.changed()
        }
    }

    protected fun denied(permission: String, title: Int, message: Int) {
        if (a.shouldShowRequestPermissionRationale(permission)) return
        Dialogs.builder(a).setTitle(title).setMessage(message)
            .setNegativeButton(android.R.string.cancel, null)
            .setPositiveButton(R.string.settings_title) { _, _ -> a.openPermissions() }.show()
    }
}

internal fun Device.tile() = when (this) {
    Device.PHONE, Device.PHONE_18 -> Tile(Signs.Phone, Hue.Blue)
    Device.PAD -> Tile(Signs.Tablet, Hue.Indigo)
    Device.MAC -> Tile(Signs.Laptop, Hue.Slate)
    Device.WATCH -> Tile(Signs.Watch, Hue.Orange)
    Device.TV -> Tile(Signs.Tv, Hue.Purple)
    Device.HOMEVIEW -> Tile(Signs.Square, Hue.Teal)
    Device.VISION -> Tile(Signs.Goggles, Hue.Green)
}
