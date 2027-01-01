// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel

import android.Manifest
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Typeface
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.text.Spanned
import android.text.style.StyleSpan
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import dev.idroid.panel.ui.AlertButton
import dev.idroid.panel.ui.ChoiceItem
import dev.idroid.panel.ui.Code
import dev.idroid.panel.ui.CustomItem
import dev.idroid.panel.ui.Guide
import dev.idroid.panel.ui.GuideAction
import dev.idroid.panel.ui.GuidePage
import dev.idroid.panel.ui.HeroTile
import dev.idroid.panel.ui.Hue
import dev.idroid.panel.ui.Inset
import dev.idroid.panel.ui.Item
import dev.idroid.panel.ui.LocalPalette
import dev.idroid.panel.ui.Mark
import dev.idroid.panel.ui.NoteItem
import dev.idroid.panel.ui.Option
import dev.idroid.panel.ui.Overlay
import dev.idroid.panel.ui.RichText
import dev.idroid.panel.ui.Ring
import dev.idroid.panel.ui.RowItem
import dev.idroid.panel.ui.Section
import dev.idroid.panel.ui.Signs
import dev.idroid.panel.ui.Spinner
import dev.idroid.panel.ui.Stage
import dev.idroid.panel.ui.Stages
import dev.idroid.panel.ui.SwitchItem
import dev.idroid.panel.ui.Text
import dev.idroid.panel.ui.Tile
import dev.idroid.panel.ui.Toggle
import dev.idroid.panel.ui.Type
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.util.Locale
import kotlin.concurrent.thread

class SetupActivity : ScreenActivity() {
    private enum class Step { WELCOME, CHECK, BACKGROUND, FIRMWARE, READY }

    private var step by mutableStateOf(Step.WELCOME)
    private var lastSeen by mutableStateOf<Seen?>(null)
    private val seen get() = lastSeen!!
    private val overlay = Overlay()

    private lateinit var opened: Device

    private var switching by mutableStateOf<Device?>(null)

    private var startNext = false
    private var allSystems by mutableStateOf(false)

    private var commands by mutableStateOf(false)
    private var copied by mutableStateOf<String?>(null)

    private var gpu by mutableStateOf<Gpu.Probe?>(null)
    private var gpuFor: Device? = null
    private var gpuDetail = ""
    private var probing = false

    private var firmwareNext = false

    private val cpu by lazy { Setup.checkCpu() }
    private val kernelOk by lazy { Setup.kernelOk(cpu.pauth) }
    private val xclipse by lazy { Setup.xclipse() }

    override fun onCreate(savedInstanceState: Bundle?) {
        opened = Device.current(this)
        lastSeen = read(null)
        val firmware = intent.getBooleanExtra(FIRMWARE_STEP, false)
        val s = seen
        if (savedInstanceState != null) {
            step = Step.entries.find { it.name == savedInstanceState.getString("step") } ?: Step.WELCOME
            commands = savedInstanceState.getBoolean("commands")
            allSystems = savedInstanceState.getBoolean("allSystems")
            firmwareNext = savedInstanceState.getBoolean("firmwareNext")
        } else step = when {
            s.cleaning && !firmware -> Step.CHECK
            s.running || firmware -> Step.FIRMWARE
            s.hasFirmware && s.phantom == Setup.Phantom.ON -> Step.BACKGROUND
            bootRefused() -> Step.CHECK
            Setup.needsMacGuide(this) -> Step.READY
            Setup.needsVisionGuide(this) && !Setup.needed(this) -> Step.READY
            else -> Step.WELCOME
        }
        super.onCreate(savedInstanceState)
        settle()
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.RESUMED) {
                while (true) {
                    if (looking?.isActive != true) look()
                    delay(if (step == Step.BACKGROUND) 1000 else 500)
                }
            }
        }
        UpdateCheck.onLaunch(this)
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putString("step", step.name)
        outState.putBoolean("commands", commands)
        outState.putBoolean("allSystems", allSystems)
        outState.putBoolean("firmwareNext", firmwareNext)
    }

    private data class Seen(
        val device: Device,
        val installed: Set<Device>,
        val hasFirmware: Boolean,
        val running: Boolean,
        val cleaning: Boolean,
        val installing: Boolean,
        val local: Boolean,
        val staging: Boolean,
        val downloaded: Boolean,
        val hasDownload: Boolean,
        val have: Long,
        val free: String,
        val room: Boolean,
        val roomLocal: Boolean,
        val metered: Boolean,
        val phase: FirmwareDownload.Phase,
        val speed: Double,
        val retryIn: Int,
        val forWifi: Boolean,
        val downloadError: String?,
        val noSpace: Boolean,
        val installPhase: FirmwareInstall.Phase,
        val installStep: Int,
        val permille: Int,
        val installDetail: String,
        val installError: String?,
        val cpuAllowed: Boolean,
        val fast: Boolean,
        val phantom: Setup.Phantom,
        val developerOptions: Boolean,
        val battery: Boolean,
        val connections: Int,
    )

    private fun read(before: Seen?): Seen {
        val c: Context = this
        val device = Device.current(c)
        val running = DownloadService.running()
        val hasFirmware = Kernel.hasFirmware(c)
        val d = FirmwareDownload.status
        val i = FirmwareInstall.status
        val installing = DownloadService.installing()
        return Seen(
            device = device,
            installed = Device.listed().filterTo(mutableSetOf()) { it.installed(c) },
            hasFirmware = hasFirmware,
            running = running,
            cleaning = DownloadService.cleaning(),
            installing = installing,
            local = DownloadService.localRunning(),
            staging = !running && !hasFirmware && FirmwareStaging.exists(Kernel.home(c)),
            downloaded = FirmwareDownload.downloaded(c),
            hasDownload = FirmwareDownload.hasDownload(c),
            have = if (running) d.done else FirmwareDownload.have(c),
            free = Setup.bytes(Setup.freeStorage(c)),
            room = Setup.storageOk(c),
            roomLocal = Setup.storageOkLocal(c),
            metered = FirmwareDownload.metered(c),
            phase = d.phase,
            speed = d.speed,
            retryIn = d.retryIn,
            forWifi = d.metered,
            downloadError = d.error,
            noSpace = d.noSpace,
            installPhase = i.phase,
            installStep = i.step,
            permille = if (installing) (i.done * 1000 / FirmwareInstall.total()).toInt() else 0,
            installDetail = if (installing) FirmwareInstall.progressDetail(c).replaceFirstChar { it.titlecase() }
                else "",
            installError = i.error,
            cpuAllowed = Gpu.cpuAllowed(c, Kernel.home(c)),
            fast = Gpu.fastPaths(c),
            phantom = if (before == null || step == Step.BACKGROUND) Setup.phantom(c) else before.phantom,
            developerOptions = Setup.developerOptions(c),
            battery = Setup.batteryUnrestricted(c),
            connections = FirmwareConnectionChooser.get(c),
        )
    }

    private var looking: Job? = null

    private val reading = Mutex()

    private fun look() {
        if (switching != null) return
        looking?.cancel()
        looking = lifecycleScope.launch {
            lastSeen = withContext(Dispatchers.IO) { reading.withLock { read(seen) } }
            settle()
        }
    }

    private fun lookSoon() {
        lifecycleScope.launch {
            delay(100)
            look()
        }
    }

    private fun settle() {
        val s = seen
        if (s.cleaning) return
        if (s.running) step = Step.FIRMWARE
        else {
            if (step == Step.READY && !s.hasFirmware) step = Step.FIRMWARE
            if (step == Step.FIRMWARE && s.hasFirmware) step = Step.READY
            if (step == Step.FIRMWARE && !mayDraw()) {
                step = Step.CHECK
                firmwareNext = true
            } else if (step == Step.CHECK && firmwareNext && mayDraw()) {
                step = Step.FIRMWARE
                firmwareNext = false
            }
        }
        if (step == Step.CHECK && hardwareOk()) askGpu()
    }

    private fun go(to: Step) {
        firmwareNext = false
        step = to
        settle()
        look()
    }

    private fun back(): (() -> Unit)? {
        val to = when (step) {
            Step.WELCOME -> return null
            Step.CHECK -> Step.WELCOME
            Step.BACKGROUND -> Step.CHECK
            Step.FIRMWARE, Step.READY -> Step.BACKGROUND
        }
        return if (seen.running || seen.cleaning) null else { -> go(to) }
    }

    @Composable
    override fun Content() = Guide(
        if (seen.cleaning) cleaning() else when (step) {
            Step.WELCOME -> welcome()
            Step.CHECK -> check()
            Step.BACKGROUND -> background()
            Step.FIRMWARE -> firmware()
            Step.READY -> ready()
        },
        getString(R.string.back), overlay,
    )

    private fun page(
        title: CharSequence, body: CharSequence? = null, sections: List<Section> = emptyList(),
        action: GuideAction? = null, other: GuideAction? = null, note: String? = null,
        warns: Boolean = false, picture: @Composable ColumnScope.() -> Unit,
    ) = GuidePage(step.ordinal, title.toString(), body, sections, action, other, note, warns, back(), picture)

    private fun next(to: Step, enabled: Boolean = true) =
        GuideAction(getString(R.string.next), enabled) { go(to) }

    private fun cleaning() = page(words(R.string.firmware_title), words(R.string.staging_working)) {
        Spinner(62.dp, LocalPalette.current.secondary, Modifier.padding(top = 14.dp, bottom = 18.dp))
    }

    private fun welcome(): GuidePage {
        val s = seen
        val chosen = switching ?: s.device
        val all = Device.listed().toList()
        val shown = if (allSystems || all.indexOf(chosen) >= FIRST) all else all.take(FIRST)
        val rows = shown.map { d ->
            RowItem(
                "${d.system} ${d.version}",
                "${d.name} · " + if (d in s.installed) getString(R.string.welcome_installed)
                    else getString(R.string.welcome_download, Setup.bytes(d.downloadTotal())),
                icon = d.tile(), selected = d == chosen,
            ) { if (d != chosen) choose(d) }
        }
        val more = RowItem(
            getString(R.string.welcome_more), all.drop(shown.size).joinToString(" · ") {
                if (it.latest()) it.system else "${it.system} ${it.version}"
            },
            icon = Tile(Signs.More, Hue.Grey), mark = Mark.NEXT,
        ) { allSystems = true }
        val note = getString(R.string.welcome_note)
        return page(
            words(R.string.welcome_title), words(R.string.welcome_choose),
            listOf(
                Section(
                    if (shown.size < all.size) rows + more else rows,
                    footer = if (chosen == Device.VISION) getString(R.string.vision_intro) + "\n\n" + note else note,
                ),
            ),
            GuideAction(getString(R.string.welcome_start)) {
                if (switching == null) go(Step.CHECK) else startNext = true
            },
        ) { DevicePicture(chosen) }
    }

    private fun choose(d: Device) {
        if (DownloadService.running()) {
            overlay.alert(
                getString(R.string.welcome_choose), getString(R.string.settings_device_busy),
                AlertButton(getString(android.R.string.ok)),
            )
            return
        }
        if (switching != null) return
        switching = d
        val app = applicationContext
        lifecycleScope.launch {
            looking?.cancel()
            val fresh = withContext(Dispatchers.IO) {
                reading.withLock {
                    Kernel.switchTo(app, d)
                    if (Setup.needed(app)) read(seen) else null
                }
            }
            if (fresh != null) {
                lastSeen = fresh
                switching = null
                if (startNext) {
                    startNext = false
                    go(Step.CHECK)
                }
            } else {
                startActivity(
                    Intent(app, MainActivity::class.java)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK),
                )
                finish()
            }
        }
    }

    private fun hardwareOk() =
        xclipse != null && cpu.missingRequired == null && kernelOk && DeviceTier.memorySupported(Setup.totalMemory(this))

    private fun verdict() = gpu.takeIf { gpuFor == seen.device }

    private fun mayDraw() = seen.cpuAllowed || verdict()?.cpuRendering() == false

    private fun bootRefused() = intent.getBooleanExtra(GPU_STEP, false) && seen.device == opened

    private fun askGpu() {
        if (probing || verdict() != null || !Gpu.supportsHost()) return
        probing = true
        gpu = null
        val app = applicationContext
        val asked = seen.device
        thread(name = "gpu probe") {
            val answer = Gpu.probe(app)
            val detail = when (answer) {
                Gpu.Probe.NO_HOST, Gpu.Probe.REFUSED, Gpu.Probe.FAILED -> Gpu.probeDetail(this, answer)
                else -> ""
            }
            runOnUiThread {
                gpuFor = asked
                gpuDetail = detail
                gpu = answer
                probing = false
                if (!isFinishing && !isDestroyed) settle()
            }
        }
    }

    private fun check(): GuidePage {
        val s = seen
        val hardware = hardwareOk()
        val verdict = verdict()
        val host = Gpu.supportsHost()
        val asking = hardware && host && verdict == null
        val refused = hardware && !asking && !mayDraw()
        val unsupported = !hardware || refused && verdict != Gpu.Probe.FAILED
        val finding = when {
            asking -> getString(R.string.gpu_checking)
            verdict != null -> words(verdict.message(s.device, s.cpuAllowed))
            else -> words(if (s.cpuAllowed) R.string.gpu_old_android else R.string.gpu_required_android)
        }
        val rows = listOf(chip(), processor(), kernel(), memory()) + listOfNotNull(
            RowItem(
                getString(R.string.gpu_title), finding.takeIf { !refused || !unsupported },
                icon = Tile(Signs.Graphics, if (refused && unsupported) Hue.Red else Hue.Purple),
                mark = when {
                    asking -> Mark.BUSY
                    refused -> if (unsupported) Mark.FAILED else Mark.WARNING
                    verdict == null || verdict.cpuRendering() -> Mark.WARNING
                    else -> Mark.OK
                },
            ).takeIf { hardware },
            storage(true).takeIf { !unsupported },
        )
        val noCamera = s.device.iphone() && hardware && s.cpuAllowed && !asking &&
            verdict?.cpuRendering() != false && verdict != Gpu.Probe.SERVICES
        val again = {
            if (verdict == Gpu.Probe.FAILED) gpu = null
            settle()
            look()
        }
        val sections = buildList {
            add(Section(rows, footer = when {
                refused && s.device == Device.VISION -> getString(R.string.vision_gpu_required)
                refused && unsupported && s.hasFirmware -> words(R.string.gpu_required_before).toString()
                noCamera -> getString(R.string.gpu_camera_unavailable)
                else -> null
            }))
            if (hardware && verdict != null && gpuDetail.isNotEmpty()) add(Section(
                listOfNotNull(
                    copy(R.string.gpu_copy, getString(R.string.gpu_title), gpuDetail, gpuDetail),
                    RowItem(getString(R.string.retry), action = true, onClick = again)
                        .takeIf { verdict == Gpu.Probe.FAILED && !refused },
                ),
                footer = getString(R.string.gpu_required_report).takeIf { refused && unsupported },
            ))
            if (!unsupported && !refused && !asking && s.device.ios()) add(Section(
                listOf(SwitchItem(getString(R.string.settings_gpu_fast), s.fast) {
                    Gpu.setFastPaths(this@SetupActivity, it)
                    look()
                }),
                header = getString(R.string.setup_gpu_paths_title),
                footer = getString(if (s.fast) R.string.settings_gpu_fast_on else R.string.settings_gpu_fast_off) +
                    "\n\n" + getString(R.string.setup_gpu_paths_later),
            ))
            val room = listOfNotNull(
                cleanup(),
                cancelDownload().takeIf { unsupported || refused || !s.roomLocal },
            )
            if (room.isNotEmpty()) add(Section(room))
        }
        val byCpu = GuideAction(getString(R.string.gpu_cpu_anyway)) { chooseCpu() }
            .takeIf { hardware && !s.cpuAllowed && s.device != Device.VISION && (refused || bootRefused() && !asking) }
        if (unsupported) return page(
            getString(R.string.device_unsupported_title),
            finding.takeIf { hardware },
            sections,
            GuideAction(getString(R.string.device_supported_list)) {
                UpdateCheck.open(this, UpdateCheck.SOURCE + "#supported-phones")
            },
            byCpu,
        ) {
            HeroTile(
                when {
                    cpu.missingRequired != null -> Signs.Processor
                    xclipse == null -> Signs.Graphics
                    !kernelOk -> Signs.Kernel
                    !hardware -> Signs.Memory
                    else -> Signs.Graphics
                },
                Hue.Red,
            )
        }
        val failed = bootRefused() && s.hasFirmware
        return page(
            words(R.string.device_title), words(if (bootRefused()) R.string.gpu_start_failed else R.string.device_body),
            sections,
            when {
                refused || !s.roomLocal -> GuideAction(getString(R.string.retry), onClick = again)
                failed && !asking -> GuideAction(words(R.string.first_boot_start).toString()) { openApp() }
                else -> next(Step.BACKGROUND, !asking)
            },
            byCpu,
            note = getString(R.string.vision_start_warning).takeIf { failed && s.device == Device.VISION },
            warns = true,
        ) { HeroTile(Signs.Shield, Hue.Blue) }
    }

    private fun chip() = RowItem(
        getString(R.string.device_chip),
        xclipse?.let { words(R.string.device_chip_ok, it) } ?: words(R.string.device_chip_bad),
        icon = Tile(Signs.Graphics, if (xclipse != null) Hue.Purple else Hue.Red),
        mark = if (xclipse != null) Mark.OK else Mark.FAILED,
    )

    private fun processor(): RowItem {
        val missing = cpu.missingRequired
        val emulated = cpu.emulated
        return RowItem(
            getString(R.string.device_cpu),
            when {
                missing == "" -> words(R.string.device_cpu_not64)
                missing != null -> words(R.string.device_cpu_bad, missing)
                emulated != null -> words(R.string.device_cpu_emulated, emulated)
                else -> words(R.string.device_cpu_ok)
            },
            icon = Tile(Signs.Processor, Hue.Blue),
            mark = if (missing != null) Mark.FAILED else if (emulated != null) Mark.WARNING else Mark.OK,
        )
    }

    private fun kernel(): RowItem {
        val release = Setup.kernelRelease().substringBefore('-')
        return RowItem(
            getString(R.string.device_kernel),
            when {
                kernelOk -> getString(R.string.device_kernel_ok, release)
                cpu.pauth == true -> getString(R.string.device_kernel_bad_pac)
                else -> getString(R.string.device_kernel_bad, release, Setup.kernelMinVersion(cpu.pauth))
            },
            icon = Tile(Signs.Kernel, Hue.Slate), mark = if (kernelOk) Mark.OK else Mark.FAILED,
        )
    }

    private fun memory(): RowItem {
        val total = Setup.totalMemory(this)
        val sold = DeviceTier.soldMemoryGb(total)
        val size = "$sold GB"
        val phone = sold == 6 && seen.device.iphone()
        val supported = DeviceTier.memorySupported(total)
        return RowItem(
            getString(R.string.device_memory),
            when {
                sold == 0 -> Setup.bytes(total)
                !supported -> words(R.string.device_memory_bad, size)
                sold >= 8 -> size
                phone -> words(R.string.device_memory_supported, size)
                else -> words(R.string.device_memory_low, size)
            },
            icon = Tile(Signs.Memory, Hue.Teal),
            mark = if (!supported) Mark.FAILED else if (sold == 0 || sold >= 8 || phone) Mark.OK else Mark.WARNING,
        )
    }

    private fun storage(local: Boolean): RowItem {
        val s = seen
        val ok = s.room || local && s.roomLocal
        return RowItem(
            getString(R.string.device_storage),
            when {
                s.hasFirmware -> getString(R.string.device_storage_installed, s.free)
                s.room -> getString(R.string.device_storage_ok, s.free)
                ok -> words(R.string.device_storage_local, s.free, Setup.bytes(Setup.storageNeeded(this)))
                else -> getString(
                    R.string.device_storage_low, s.free,
                    Setup.bytes(if (local) Setup.storageNeededLocal(this) else Setup.storageNeeded(this)),
                )
            },
            icon = Tile(Signs.Disk, Hue.Orange),
            mark = if (s.room) Mark.OK else if (ok) Mark.WARNING else Mark.FAILED,
        )
    }

    private fun cleanup(): Item? {
        val device = seen.device
        if (!seen.staging) return null
        return RowItem(getString(R.string.staging_clean), icon = Tile(Signs.Trash, Hue.Slate), action = true) {
            overlay.alert(
                getString(R.string.staging_title, device.title()), words(R.string.staging_detail),
                AlertButton(getString(android.R.string.cancel)),
                AlertButton(getString(R.string.staging_clean)) {
                    if (device == Device.current(this) && !DownloadService.running()) DownloadService.clean(this, device)
                    look()
                },
            )
        }
    }

    private fun cancelDownload(): Item? {
        val s = seen
        if (s.running || s.hasFirmware || !s.hasDownload) return null
        return RowItem(getString(R.string.firmware_cancel), danger = true) {
            overlay.alert(
                getString(R.string.firmware_cancel),
                if (s.have > 0) getString(R.string.firmware_cancel_detail, Setup.bytes(s.have))
                    else getString(R.string.firmware_delete),
                AlertButton(getString(android.R.string.cancel)),
                AlertButton(getString(R.string.firmware_cancel_confirm), danger = true) { deleteDownload() },
            )
        }
    }

    private fun deleteDownload() {
        if (!DownloadService.running()) FirmwareDownload.delete(this)
        look()
    }

    private fun chooseCpu() = overlay.alert(
        getString(R.string.gpu_cpu_title), words(R.string.gpu_cpu_detail),
        AlertButton(
            getString(R.string.gpu_cpu_confirm), wait = CPU_CONFIRM_SECONDS,
            waiting = { getString(R.string.gpu_cpu_wait, it) },
        ) {
            Gpu.chooseCpu(this, true)
            if (bootRefused()) openApp()
            else {
                if (!probing) gpu = null
                look()
            }
        },
        AlertButton(getString(android.R.string.cancel)),
    )

    private fun background(): GuidePage {
        val s = seen
        val limited = s.phantom == Setup.Phantom.ON
        val way = PhantomGuide.of(limited, s.developerOptions, Build.VERSION.SDK_INT)
        val limit = RowItem(
            getString(R.string.phantom_item),
            getString(
                when (s.phantom) {
                    Setup.Phantom.NONE -> R.string.phantom_not_needed
                    Setup.Phantom.OFF -> R.string.phantom_off
                    Setup.Phantom.ADB -> R.string.phantom_adb_confirmed
                    Setup.Phantom.ON -> R.string.phantom_on
                },
            ),
            icon = Tile(Signs.Processes, Hue.Orange), mark = if (limited) Mark.WARNING else Mark.OK,
        )
        val allow = { Setup.requestBatteryUnrestricted(this) }
        val developer = {
            open(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS, "disable_phantom_process_monitor")
        }
        val battery = RowItem(
            getString(R.string.battery_item), words(if (s.battery) R.string.battery_off else R.string.battery_on),
            icon = Tile(Signs.Battery, Hue.Green), mark = if (s.battery) Mark.OK else Mark.WARNING,
            onClick = allow.takeIf { !s.battery },
        )
        val maker = Build.MANUFACTURER.lowercase(Locale.ROOT)
        val vendor = getString(R.string.vendor_hint).takeIf { STRICT_MAKERS.any { it in maker } }
        val withComputer = way.commands(commands)
        val sections = if (!limited) listOf(Section(listOf(limit, battery), footer = vendor)) else listOfNotNull(
            Section(
                listOfNotNull(
                    limit,
                    CustomItem("") { Steps(way) }.takeIf { way.steps() },
                    RowItem(getString(R.string.phantom_step_skip), action = true, onClick = developer)
                        .takeIf { way.showStep1() },
                    RowItem(getString(R.string.phantom_other_way), action = true) { commands = true }
                        .takeIf { !withComputer },
                ),
            ),
            computer(way, maker).takeIf { withComputer },
            Section(listOf(battery), footer = vendor),
        )
        val skip = GuideAction(getString(R.string.battery_skip_confirm)) {
            overlay.alert(
                getString(R.string.battery_warn_title), words(R.string.battery_warn_body),
                AlertButton(getString(R.string.battery_skip_confirm)) { go(Step.FIRMWARE) },
                AlertButton(getString(R.string.battery_allow), onClick = allow),
            )
        }
        val (action, other) = when {
            way.showStep1() -> GuideAction(getString(R.string.phantom_open_about)) {
                open(Settings.ACTION_DEVICE_INFO_SETTINGS, "build_number")
            } to null
            way.steps() -> GuideAction(getString(R.string.phantom_open_devoptions), onClick = developer) to null
            limited -> GuideAction(getString(if (copied == ADB) R.string.phantom_copied else R.string.phantom_copy)) {
                copy(ADB, Setup.PHANTOM_ADB_COMMANDS)
            } to null
            BatteryPrompt.confirmSetupSkip(s.battery) ->
                GuideAction(getString(R.string.battery_allow), onClick = allow) to skip
            else -> next(Step.FIRMWARE) to null
        }
        return page(
            words(R.string.background_title), words(R.string.background_body).takeIf { limited }, sections, action, other,
        ) { if (limited) HeroTile(Signs.Processes, Hue.Orange) else HeroTile(Signs.Battery, Hue.Green) }
    }

    @Composable
    private fun Steps(way: PhantomGuide) {
        val first = way.showStep1()
        val switch = words(R.string.phantom_how_settings)
        val showOptions: @Composable () -> Unit = {
            RichText(words(R.string.phantom_how_devoptions), style = Type.subhead)
        }
        val turnOn: @Composable () -> Unit = {
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                RichText(switch, style = Type.subhead)
                Inset {
                    Row(
                        Modifier.clearAndSetSemantics { },
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(bold(switch), Modifier.weight(1f), Type.subhead)
                        Toggle(true)
                    }
                }
            }
        }
        Stages(
            listOf(
                Stage(
                    getString(R.string.phantom_step1), if (first) Stage.At.NOW else Stage.At.DONE,
                    detail = showOptions.takeIf { first },
                ),
                Stage(
                    getString(R.string.phantom_step2), if (first) Stage.At.LATER else Stage.At.NOW,
                    detail = if (!first) turnOn else {
                        { RichText(switch, style = Type.subhead, color = LocalPalette.current.secondary) }
                    },
                ),
            ),
        )
    }

    private fun bold(text: CharSequence): String {
        val span = (text as? Spanned)?.getSpans(0, text.length, StyleSpan::class.java)
            ?.firstOrNull { it.style and Typeface.BOLD != 0 } ?: return text.toString()
        return text.substring(text.getSpanStart(span), text.getSpanEnd(span))
    }

    private fun computer(way: PhantomGuide, maker: String) = Section(
        listOfNotNull(
            CustomItem("") {
                Column(
                    Modifier.padding(horizontal = 16.dp, vertical = 14.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    RichText(
                        words(if (way.steps()) R.string.phantom_how_adb_fallback else R.string.phantom_how_adb),
                        style = Type.subhead,
                    )
                    if ("xiaomi" in maker || "redmi" in maker || "poco" in maker) RichText(
                        words(R.string.phantom_adb_xiaomi), style = Type.subhead, color = LocalPalette.current.warn,
                    )
                    Code(Setup.PHANTOM_ADB_COMMANDS)
                }
            },
            copy(R.string.phantom_copy, ADB, Setup.PHANTOM_ADB_COMMANDS).takeIf { way.steps() },
            CustomItem("") {
                Column(
                    Modifier.padding(horizontal = 16.dp, vertical = 14.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    Text(
                        getString(R.string.phantom_adb_verify, getString(R.string.phantom_did_adb)), style = Type.subhead,
                    )
                    Code("adb shell \"dumpsys activity settings | grep max_phantom_processes\"")
                }
            }.takeIf { way.takesWord() },
            RowItem(getString(R.string.phantom_did_adb), action = true) {
                Setup.phantomLiftedWithAdb(this)
                look()
            }.takeIf { way.takesWord() },
        ),
        footer = getString(R.string.phantom_adb_note).takeIf { way.takesWord() },
    )

    private fun firmware(): GuidePage {
        val s = seen
        val failed = s.installError.takeIf { !s.running && s.installPhase == FirmwareInstall.Phase.FAILED }
            ?.let { NoteItem(it, mark = Mark.FAILED) }
        return when {
            s.installing || s.local || s.running && s.downloaded -> page(
                words(R.string.notification_title_install),
                when {
                    s.installing -> s.installDetail
                    s.local -> words(R.string.local_install)
                    else -> getString(R.string.install_starting)
                },
                listOf(Section(listOf(stages()))),
                GuideAction(getString(R.string.local_cancel), quiet = true) { DownloadService.pause(this); lookSoon() }
                    .takeIf { s.local },
                note = getString(R.string.install_leave),
            ) { Done(s.permille / 1000f, null) }
            s.downloaded -> page(
                words(R.string.firmware_title), words(R.string.firmware_downloaded),
                listOfNotNull(
                    failed?.let { Section(listOf(it)) },
                    Section(
                        listOfNotNull(
                            cleanup(),
                            RowItem(getString(R.string.firmware_delete), danger = true) { deleteDownload() },
                        ),
                    ),
                ),
                GuideAction(getString(R.string.install_start)) {
                    DownloadService.start(this, false)
                    FirmwareInstall.status.phase = FirmwareInstall.Phase.RUNNING
                    lookSoon()
                },
                note = words(R.string.install_body).toString(),
            ) { HeroTile(Signs.Download, Hue.Blue) }
            s.running -> page(
                words(R.string.notification_title), progress(),
                listOf(Section(listOf(stages()))),
                GuideAction(getString(R.string.firmware_pause), quiet = true) { DownloadService.pause(this); lookSoon() },
                note = getString(R.string.install_leave),
            ) { Download() }
            else -> download(failed)
        }
    }

    private fun download(failed: Item?): GuidePage {
        val s = seen
        val d = s.device
        val size = Setup.bytes(FirmwareDownload.total(this))
        val connections = FirmwareConnections.CHOICES
        val notes = listOfNotNull(
            failed,
            NoteItem(progress(), mark = Mark.FAILED).takeIf { s.phase == FirmwareDownload.Phase.FAILED },
        )
        return page(
            words(R.string.firmware_title),
            if (s.hasDownload) getString(R.string.firmware_paused).takeIf { s.phase != FirmwareDownload.Phase.FAILED }
                else getString(R.string.firmware_body, d.version, d.build, d.name, size, d.system),
            listOfNotNull(
                Section(notes).takeIf { notes.isNotEmpty() },
                Section(
                    listOfNotNull(
                        storage(false),
                        RowItem(
                            words(R.string.local_open).toString(), words(R.string.local_hint),
                            icon = Tile(Signs.File, Hue.Purple), mark = Mark.NEXT,
                        ) { pickLocal() }.takeIf { s.have == 0L && s.roomLocal },
                        ChoiceItem(
                            getString(R.string.settings_download_connections), "${s.connections}",
                            { connections.map { Option(FirmwareConnectionChooser.label(this, it)) } },
                            connections.indexOf(s.connections), icon = Tile(Signs.Connections, Hue.Slate),
                        ) {
                            getSharedPreferences("panel", MODE_PRIVATE).edit()
                                .putInt(FirmwareConnections.KEY, connections[it]).apply()
                            look()
                        },
                    ),
                    footer = words(R.string.firmware_connections_hint).toString(),
                ),
                listOfNotNull(cleanup(), cancelDownload()).takeIf { it.isNotEmpty() }?.let { Section(it) },
            ),
            when {
                !s.room -> GuideAction(getString(R.string.retry)) { look() }
                s.hasDownload -> GuideAction(getString(R.string.firmware_resume)) { startDownload(s.metered) }
                else -> GuideAction("${getString(R.string.firmware_download)} · $size") { startDownload(s.metered) }
            },
            note = getString(R.string.firmware_metered, size).takeIf { s.metered && s.room }, warns = true,
        ) { if (s.hasDownload) Download() else HeroTile(Signs.Download, Hue.Blue) }
    }

    @Composable
    private fun Download() {
        val total = FirmwareDownload.status.total.coerceAtLeast(1L)
        Done(
            (seen.have.toFloat() / total).coerceIn(0f, 1f),
            getString(R.string.firmware_progress, Setup.bytes(seen.have), Setup.bytes(total)),
        )
    }

    @Composable
    private fun Done(part: Float, detail: String?) = Column(Modifier.padding(bottom = 22.dp)) {
        Ring(part) {
            Text("${(part * 100).toInt()}%", style = Type.largeTitle.copy(fontSize = 46.sp, lineHeight = 54.sp))
            detail?.let { Text(it, style = Type.footnote, color = LocalPalette.current.secondary) }
        }
    }

    private fun progress(): CharSequence {
        val s = seen
        return when (s.phase) {
            FirmwareDownload.Phase.DOWNLOADING -> if (s.speed <= 0) getString(R.string.firmware_connecting)
                else getString(
                    R.string.firmware_speed, Setup.bytes(s.speed.toLong()),
                    Setup.duration(this, ((FirmwareDownload.status.total - s.have) / s.speed).toLong()),
                )
            FirmwareDownload.Phase.WAITING -> if (s.forWifi) Setup.waitingForWifi(this)
                else getString(R.string.firmware_waiting, s.retryIn)
            FirmwareDownload.Phase.VERIFYING -> getString(R.string.firmware_verifying)
            FirmwareDownload.Phase.PAUSED -> getString(R.string.firmware_paused)
            FirmwareDownload.Phase.FAILED -> getString(
                R.string.firmware_error, if (s.noSpace) getString(R.string.firmware_no_space) else s.downloadError,
            )
            FirmwareDownload.Phase.CONNECTING -> getString(R.string.firmware_connecting)
            FirmwareDownload.Phase.IDLE, FirmwareDownload.Phase.DONE -> ""
        }
    }

    private fun stages(): Item {
        val s = seen
        val weights = s.device.installWeights
        val long = weights.indices.filter { weights[it] >= 100_000_000 }
        val installs = s.installing || s.downloaded
        val at = if (installs) long.firstOrNull { it >= s.installStep } ?: long.last() else -1
        val stages = listOfNotNull(
            Stage(getString(R.string.firmware_download), if (installs) Stage.At.DONE else Stage.At.NOW)
                .takeIf { !s.local },
        ) + long.map {
            Stage(
                FirmwareInstall.stepText(this, it),
                if (it < at) Stage.At.DONE else if (it == at) Stage.At.NOW else Stage.At.LATER,
            )
        }
        return CustomItem("") { Stages(stages) }
    }

    private fun startDownload(warned: Boolean) {
        if (Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) notifications.launch(Manifest.permission.POST_NOTIFICATIONS)
        DownloadService.start(this, warned && FirmwareDownload.metered(this))
        FirmwareDownload.status.phase = FirmwareDownload.Phase.CONNECTING
        FirmwareInstall.status.phase = FirmwareInstall.Phase.IDLE
        lookSoon()
    }

    private val notifications = registerForActivityResult(ActivityResultContracts.RequestPermission()) { }

    private val local = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val uri = result.data?.data
        if (result.resultCode == RESULT_OK && uri != null && !DownloadService.running() && !Kernel.hasFirmware(this) &&
            !FirmwareDownload.downloaded(this) && FirmwareDownload.have(this) == 0L && Setup.storageOkLocal(this)
        ) {
            DownloadService.startLocal(this, uri)
            lookSoon()
        }
    }

    private fun pickLocal() = local.launch(
        Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION),
    )

    private fun ready(): GuidePage {
        val device = seen.device
        val tips = when (device) {
            Device.VISION -> emptyList()
            Device.MAC -> listOf(
                NoteItem(words(R.string.first_boot_mac_login), Tile(Signs.Person, Hue.Blue)),
                NoteItem(words(R.string.first_boot_mac_touch), Tile(Signs.Hand, Hue.Purple)),
                NoteItem(words(R.string.first_boot_mac_keyboard), Tile(Signs.Keyboard, Hue.Slate)),
                NoteItem(words(R.string.first_boot_mac_open), Tile(Signs.Plug, Hue.Green)),
            )
            else -> listOf(
                NoteItem(words(R.string.first_boot_keep_open), Tile(Signs.Eye, Hue.Blue)),
                NoteItem(words(R.string.first_boot_power), Tile(Signs.Plug, Hue.Green)),
                NoteItem(words(R.string.first_boot_back), Tile(Signs.Hand, Hue.Purple)),
            )
        }
        return page(
            words(R.string.first_boot_title),
            words(
                when (device) {
                    Device.VISION -> R.string.vision_intro
                    Device.MAC -> R.string.first_boot_body_mac
                    else -> R.string.first_boot_body
                },
            ),
            listOfNotNull(Section(tips).takeIf { tips.isNotEmpty() }),
            GuideAction(words(R.string.first_boot_start).toString(), seen.hasFirmware) {
                Setup.markDone(this, device)
                openApp()
            },
            note = getString(R.string.vision_start_warning).takeIf { device == Device.VISION },
            warns = true,
        ) { DevicePicture(device) }
    }

    private fun openApp() {
        startActivity(Intent(this, MainActivity::class.java))
        finish()
    }

    private fun copy(title: Int, label: String, text: String, detail: String? = null) = RowItem(
        getString(if (copied == label) R.string.phantom_copied else title), detail,
        icon = Tile(Signs.Copy, Hue.Slate), action = true,
    ) { copy(label, text) }

    private fun copy(label: String, text: String) {
        getSystemService(ClipboardManager::class.java).setPrimaryClip(ClipData.newPlainText(label, text))
        copied = label
    }

    private fun open(action: String, key: String) = try {
        startActivity(Intent(action).putExtra(":settings:fragment_args_key", key))
    } catch (_: RuntimeException) {
        startActivity(Intent(Settings.ACTION_SETTINGS))
    }

    private fun words(text: Int, vararg args: Any): CharSequence =
        seen.device.words(if (args.isEmpty()) getText(text) else getString(text, *args))

    companion object {
        const val FIRMWARE_STEP = "dev.idroid.panel.setup.FIRMWARE"

        const val GPU_STEP = "dev.idroid.panel.setup.GPU"

        private const val FIRST = 4

        private const val CPU_CONFIRM_SECONDS = 8

        private const val ADB = "adb"

        private val STRICT_MAKERS =
            listOf("xiaomi", "redmi", "huawei", "honor", "oppo", "vivo", "realme", "oneplus", "meizu")
    }
}
