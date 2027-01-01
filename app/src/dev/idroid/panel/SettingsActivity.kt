// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel

import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.SharedPreferences
import android.hardware.display.DisplayManager
import android.icu.text.ListFormatter
import android.net.Uri
import android.os.Bundle
import android.view.Display
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import dev.idroid.panel.ui.ActionBar
import dev.idroid.panel.ui.AlertButton
import dev.idroid.panel.ui.LocalOverlay
import dev.idroid.panel.ui.LocalPalette
import dev.idroid.panel.ui.Mark
import dev.idroid.panel.ui.Page
import dev.idroid.panel.ui.RowItem
import dev.idroid.panel.ui.SearchField
import dev.idroid.panel.ui.Section
import dev.idroid.panel.ui.SectionCard
import dev.idroid.panel.ui.Text
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlin.concurrent.thread

class SettingsActivity : ScreenActivity() {
    private lateinit var model: String
    private lateinit var entry: Pages
    private lateinit var page: SettingsPage
    private var focus by mutableStateOf<String?>(null)
    private var inFront by mutableStateOf(false)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        model = Device.current(this).key()
        val wanted = intent.getStringExtra(EXTRA_PAGE)
        entry = Pages.entries.find { it.name == wanted } ?: Pages.MAIN
        page = entry.make(this)
        if (!page.available) finish()
        if (savedInstanceState == null) focus = intent.getStringExtra(EXTRA_FOCUS)
        WindowBrightness.apply(this)
    }

    override fun onStart() {
        super.onStart()
        HostPrivilege.addListener(privilege)
        KeyboardCapture.addStatusListener(refresh)
        panel.registerOnSharedPreferenceChangeListener(elsewhere)
        getSystemService(DisplayManager::class.java).registerDisplayListener(displays, null)
    }

    override fun onStop() {
        HostPrivilege.removeListener(privilege)
        KeyboardCapture.removeStatusListener(refresh)
        panel.unregisterOnSharedPreferenceChangeListener(elsewhere)
        getSystemService(DisplayManager::class.java).unregisterDisplayListener(displays)
        page.left()
        super.onStop()
    }

    override fun onResume() {
        super.onResume()
        if (isFinishing) return
        WindowBrightness.apply(this)
        if (Device.current(this).key() != model) return if (entry == Pages.MAIN) recreate() else finish()
        inFront = true
        page.shown()
    }

    override fun onPause() {
        inFront = false
        super.onPause()
    }

    @Suppress("OVERRIDE_DEPRECATION", "DEPRECATION")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        InstallActivity.picked(this, requestCode, resultCode, data)
        AndroidFolder.picked(this, requestCode, resultCode, data)
    }

    @Suppress("OVERRIDE_DEPRECATION", "DEPRECATION")
    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (permissions.isEmpty() || grantResults.isEmpty()) return
        page.answered(requestCode, permissions[0], grantResults[0] == android.content.pm.PackageManager.PERMISSION_GRANTED)
        changed()
    }

    private val panel get() = getSharedPreferences("panel", MODE_PRIVATE)
    private val refresh = Runnable { runOnUiThread { changed() } }
    private val privilege = HostPrivilege.Listener { refresh.run() }
    private val elsewhere = SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
        if (MacTouchMode.changed(key) || key == PanelView.PAD_ZOOM || key == IconCache.REBUILD + model) changed()
    }
    private val displays = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(id: Int) = changed()
        override fun onDisplayRemoved(id: Int) = changed()
        override fun onDisplayChanged(id: Int) = if (id != Display.DEFAULT_DISPLAY) changed() else Unit
    }

    @Composable
    override fun Content() {
        if (entry == Pages.MAIN) return Main()
        val sections = rows().value
        var waiting by remember { mutableIntStateOf(0) }
        LaunchedEffect(revision) {
            waiting = withContext(Dispatchers.IO) { BootedSettings.waiting(applicationContext) }
        }
        Page(getString(page.title), getString(R.string.back), ::finish, if (waiting > 0) { { Restart(waiting) } } else null) {
            page.Header()
            sections.forEach { SectionCard(it, focus) }
        }
        if (inFront) SideEffect { page.settle() }
    }

    @Composable
    private fun rows() = remember(revision) { derivedStateOf { page.sections() } }

    @Composable
    private fun Main() {
        var query by rememberSaveable { mutableStateOf("") }
        var index by remember { mutableStateOf<List<SettingsSearch.Row>?>(null) }
        val typed = query.isNotBlank()
        LaunchedEffect(typed, revision) {
            if (typed) index = withContext(Dispatchers.Default) { search.index() }
        }
        BackHandler(typed) { query = "" }
        val sections by rows()
        Page(getString(page.title), getString(R.string.back), null, {
            SearchField(query, getString(R.string.settings_search_hint), getString(android.R.string.cancel)) {
                query = it
                focus = null
            }
        }) {
            if (!typed) return@Page sections.forEach { SectionCard(it, focus) }
            val rows = SettingsSearch.find(index ?: return@Page, query)
            if (rows.isEmpty()) return@Page Text(
                getString(R.string.settings_search_empty), Modifier.fillMaxWidth().padding(top = 80.dp),
                color = LocalPalette.current.secondary, align = TextAlign.Center,
            )
            SectionCard(Section(rows.map { row ->
                RowItem(row.title, row.place, row.page.icon, Mark.NEXT) {
                    if (row.page != Pages.MAIN) open(row.page, row.title) else {
                        query = ""
                        focus = row.title
                    }
                }
            }))
        }
    }

    private val search by lazy { SettingsSearch(this) }

    @Composable
    private fun Restart(waiting: Int) {
        val overlay = LocalOverlay.current
        val device = Device.current(this)
        ActionBar(
            resources.getQuantityString(R.plurals.settings_waiting, waiting, waiting),
            device.words(getString(R.string.settings_waiting_detail)).toString(),
            getString(R.string.settings_waiting_restart),
        ) {
            val question = getString(R.string.settings_serial_restart, device.system)
            if (DownloadService.running() || Installer.busy()) overlay.alert(
                question, getString(R.string.settings_device_busy), AlertButton(getString(android.R.string.ok)),
            ) else overlay.alert(
                question, getString(R.string.settings_waiting_restart_detail, ending(device)),
                AlertButton(getString(R.string.update_later)),
                AlertButton(getString(R.string.settings_waiting_restart), danger = true) {
                    val app = applicationContext
                    thread(name = "restart guest") {
                        Kernel.restart(app)
                        runOnUiThread { reopen(Intent(app, MainActivity::class.java)) }
                    }
                },
            )
        }
    }

    private fun ending(device: Device): String =
        if (!Kernel.companionRunning(this)) device.system
        else ListFormatter.getInstance(resources.configuration.locales[0]).format(device.system, Device.WATCH.system)

    internal fun open(page: Pages, focus: String? = null) =
        startActivity(Intent(this, SettingsActivity::class.java).putExtra(EXTRA_PAGE, page.name).putExtra(EXTRA_FOCUS, focus))

    internal fun reopen(screen: Intent) {
        startActivity(screen.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK))
        finish()
    }

    internal fun openPermissions() = openAndroid(
        Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)),
        Intent(android.provider.Settings.ACTION_SETTINGS),
    )

    internal fun openAndroid(vararg pages: Intent) {
        for (page in pages) try {
            return startActivity(page)
        } catch (_: ActivityNotFoundException) {
        }
        say(pages.last().action.orEmpty())
    }

    internal fun say(text: Int) = say(getString(text))
    internal fun say(text: String) = Toast.makeText(this, text, Toast.LENGTH_LONG).show()

    internal fun busy(): Boolean {
        if (DownloadService.running()) say(R.string.settings_device_busy)
        else if (Installer.busy()) say(Installer.busyMessage())
        else return false
        return true
    }

    companion object {
        private const val EXTRA_PAGE = "page"
        private const val EXTRA_FOCUS = "focus"
    }
}
