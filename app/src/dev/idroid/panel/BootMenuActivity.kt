// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.view.MotionEvent
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.lifecycle.lifecycleScope
import dev.idroid.panel.ui.Guide
import dev.idroid.panel.ui.GuideAction
import dev.idroid.panel.ui.GuidePage
import dev.idroid.panel.ui.Overlay
import dev.idroid.panel.ui.RowItem
import dev.idroid.panel.ui.Section
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class BootMenuActivity : ScreenActivity() {
    private lateinit var systems: List<Device>
    private lateinit var preferred: Device
    private val overlay = Overlay()
    private var left by mutableIntStateOf(SECONDS)
    private var waiting by mutableStateOf(true)
    private var countdown: Job? = null
    private var chosen = false

    override fun onCreate(savedInstanceState: Bundle?) {
        systems = installed(this)
        val current = Device.current(this)
        preferred = if (current in systems) current else systems.firstOrNull() ?: current
        waiting = savedInstanceState == null
        super.onCreate(savedInstanceState)
        if (systems.isEmpty()) boot(current)
        else if (waiting) countdown = lifecycleScope.launch {
            while (left > 0) {
                delay(1000)
                left--
            }
            boot(preferred)
        }
    }

    @Composable
    override fun Content() = Guide(
        GuidePage(
            0, getString(R.string.boot_title),
            if (waiting) getString(R.string.boot_auto, preferred.system, left) else getString(R.string.boot_pick),
            listOf(Section(systems.map { d ->
                RowItem(
                    "${d.system} ${d.version}",
                    if (d == preferred) "${d.name} · ${getString(R.string.boot_last)}" else d.name,
                    icon = d.tile(), selected = d == preferred,
                ) { boot(d) }
            })),
            GuideAction(getString(R.string.boot_settings), quiet = true) {
                startActivity(Intent(this, SettingsActivity::class.java))
            },
        ) { DevicePicture(preferred) },
        getString(R.string.back), overlay,
    )

    private fun stay() {
        countdown?.cancel()
        waiting = false
    }

    override fun dispatchTouchEvent(e: MotionEvent): Boolean {
        if (e.actionMasked == MotionEvent.ACTION_DOWN) stay()
        return super.dispatchTouchEvent(e)
    }

    override fun onPause() {
        super.onPause()
        if (!chosen) stay()
    }

    private fun boot(d: Device) {
        if (chosen) return
        chosen = true
        val app = applicationContext
        lifecycleScope.launch {
            if (d != Device.current(app)) withContext(Dispatchers.IO) { Kernel.switchTo(app, d) }
            startActivity(
                Intent(app, MainActivity::class.java).putExtra(CHOSEN, true)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK),
            )
            finish()
            @Suppress("DEPRECATION")
            overridePendingTransition(0, 0)
        }
    }

    companion object {
        const val CHOSEN = "dev.xlipse.panel.CHOSEN"
        private const val SECONDS = 5

        private fun installed(c: Context) = Device.listed().filter { it.installed(c) }

        @JvmStatic
        fun show(from: Activity, saved: Bundle?): Boolean {
            val launch = from.intent
            if (saved != null || launch?.action != Intent.ACTION_MAIN || launch.getBooleanExtra(CHOSEN, false) ||
                Kernel.started() || installed(from).isEmpty()
            ) return false
            from.startActivity(
                Intent(from, BootMenuActivity::class.java)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK),
            )
            from.finish()
            return true
        }
    }
}
