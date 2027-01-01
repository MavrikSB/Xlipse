// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.relocation.BringIntoViewRequester
import androidx.compose.foundation.relocation.bringIntoViewRequester
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay

sealed interface Item {
    val title: String
    val icon: Tile? get() = null
    val keywords: String get() = ""
}

class Tile(val sign: Signs, val color: Color)

class SwitchItem(
    override val title: String, val on: Boolean, override val keywords: String = "", val onChange: (Boolean) -> Unit,
) : Item

class ChoiceItem(
    override val title: String,
    val value: String,
    val options: () -> List<Option>,
    val selected: Int,
    val note: String? = null,
    val enabled: Boolean = true,
    val again: Boolean = false,
    override val icon: Tile? = null,
    override val keywords: String = "",
    val onPick: (Int) -> Unit,
) : Item

enum class Mark { OK, WARNING, FAILED, BUSY, NEXT }

class RowItem(
    override val title: String,
    val detail: CharSequence? = null,
    override val icon: Tile? = null,
    val mark: Mark? = null,
    val action: Boolean = false,
    val danger: Boolean = false,
    val selected: Boolean? = null,
    val enabled: Boolean = true,
    val value: String? = null,
    override val keywords: String = "",
    val onClick: (() -> Unit)? = null,
) : Item

class NoteItem(val text: CharSequence, override val icon: Tile? = null, val mark: Mark? = null) : Item {
    override val title = text.toString()
}

class CustomItem(
    override val title: String, override val keywords: String = "", val texts: List<String> = emptyList(),
    val content: @Composable () -> Unit,
) : Item

class Section(val items: List<Item>, val header: String? = null, val footer: String? = null)

private val CARD = RoundedCornerShape(26.dp)

@Composable
fun SectionCard(section: Section, focus: String? = null) = Column(Modifier.fillMaxWidth()) {
    val palette = LocalPalette.current
    section.header?.let {
        Text(
            it, Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp).semantics { heading() },
            Type.section, palette.secondary,
        )
    }
    Column(Modifier.fillMaxWidth().clip(CARD).background(palette.card)) {
        section.items.forEachIndexed { i, item ->
            if (i > 0) Box(
                Modifier.padding(start = if (item.icon == null) 16.dp else 58.dp, end = 16.dp)
                    .fillMaxWidth().height(1.dp).background(palette.separator),
            )
            Pointed(item.title == focus) {
                when (item) {
                    is SwitchItem -> SwitchRow(item)
                    is ChoiceItem -> ChoiceRow(item)
                    is RowItem -> InfoRow(item)
                    is NoteItem -> NoteRow(item)
                    is CustomItem -> item.content()
                }
            }
        }
    }
    section.footer?.let {
        Text(it, Modifier.padding(start = 16.dp, end = 16.dp, top = 8.dp), Type.footnote, palette.secondary)
    }
}

@Composable
private fun Pointed(wanted: Boolean, row: @Composable () -> Unit) {
    if (!wanted) return row()
    val request = remember { BringIntoViewRequester() }
    val tint = remember { Animatable(0f) }
    var size by remember { mutableStateOf(IntSize.Zero) }
    val margin = with(LocalDensity.current) { 180.dp.toPx() }
    LaunchedEffect(Unit) {
        delay(250)
        request.bringIntoView(Rect(0f, -margin, size.width.toFloat(), size.height + margin))
        repeat(2) {
            tint.animateTo(1f, tween(320))
            tint.animateTo(0f, tween(480))
        }
    }
    Box(
        Modifier.bringIntoViewRequester(request).onSizeChanged { size = it }.drawWithContent {
            drawContent()
            if (tint.value > 0) drawRect(Palette.Action, alpha = .22f * tint.value)
        },
    ) { row() }
}

@Composable
private fun SwitchRow(item: SwitchItem) = Row(
    Modifier.fillMaxWidth().heightIn(min = 52.dp)
        .toggleable(item.on, role = Role.Switch, onValueChange = item.onChange)
        .padding(horizontal = 16.dp, vertical = 10.dp),
    horizontalArrangement = Arrangement.spacedBy(12.dp),
    verticalAlignment = Alignment.CenterVertically,
) {
    Text(item.title, Modifier.weight(1f))
    Toggle(item.on)
}

@Composable
private fun ChoiceRow(item: ChoiceItem) {
    val overlay = LocalOverlay.current
    val palette = LocalPalette.current
    var place by remember { mutableStateOf(Rect.Zero) }
    Row(
        Modifier.fillMaxWidth().heightIn(min = 52.dp)
            .onGloballyPositioned { place = it.boundsInWindow() }
            .clickable(item.enabled, role = Role.DropdownList) {
                overlay.menu(item.title, place, item.options(), item.selected, item.note) {
                    if (item.again || it != item.selected) item.onPick(it)
                }
            }
            .alpha(if (item.enabled) 1f else .5f)
            .padding(horizontal = 16.dp, vertical = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        item.icon?.let { IconTile(it) }
        Named(item.title, palette.ink, item.value, Modifier.weight(1f)) {
            if (item.enabled) Sign(Signs.UpDown, 17.dp, palette.secondary)
        }
    }
}

@Composable
private fun Named(title: String, ink: Color, value: String, modifier: Modifier, sign: @Composable () -> Unit) = FlowRow(
    modifier,
    horizontalArrangement = Arrangement.SpaceBetween,
    verticalArrangement = Arrangement.spacedBy(2.dp, Alignment.CenterVertically),
    itemVerticalAlignment = Alignment.CenterVertically,
) {
    Text(title, Modifier.padding(end = 12.dp), color = ink)
    Row(horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(value, Modifier.weight(1f, fill = false), color = LocalPalette.current.secondary)
        sign()
    }
}

@Composable
fun IconTile(tile: Tile, size: Dp = 30.dp) = Box(
    Modifier.size(size).background(tile.color, RoundedCornerShape(size * .27f)), Alignment.Center,
) { Sign(tile.sign, size * .64f, Color.White) }

@Composable
private fun InfoRow(item: RowItem) {
    val palette = LocalPalette.current
    val click = item.onClick
    Row(
        Modifier.fillMaxWidth().heightIn(min = 52.dp)
            .then(
                when {
                    click == null -> Modifier.semantics(mergeDescendants = true) { }
                    item.selected != null -> Modifier.selectable(
                        item.selected, item.enabled, Role.RadioButton, onClick = click,
                    )
                    else -> Modifier.clickable(item.enabled, role = Role.Button, onClick = click)
                },
            )
            .alpha(if (item.enabled) 1f else .5f)
            .padding(horizontal = 16.dp, vertical = 8.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        item.icon?.let { IconTile(it) }
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(1.dp)) {
            val ink = if (item.danger) palette.danger else if (item.action) palette.tint else palette.ink
            if (item.value == null) Text(item.title, color = ink) else Named(item.title, ink, item.value, Modifier.fillMaxWidth()) { }
            item.detail?.let {
                RichText(
                    it, style = Type.footnote, color = when (item.mark) {
                        Mark.WARNING -> palette.warn
                        Mark.FAILED -> palette.danger
                        else -> palette.secondary
                    },
                )
            }
        }
        item.selected?.let { Box(Modifier.size(21.dp)) { if (it) Sign(Signs.Check, 21.dp, palette.tint) } }
        item.mark?.let { MarkSign(it) }
    }
}

@Composable
private fun NoteRow(item: NoteItem) = Row(
    Modifier.fillMaxWidth().heightIn(min = 52.dp).padding(horizontal = 16.dp, vertical = 11.dp),
    horizontalArrangement = Arrangement.spacedBy(12.dp),
    verticalAlignment = Alignment.CenterVertically,
) {
    item.icon?.let { IconTile(it) }
    RichText(item.text, Modifier.weight(1f), Type.subhead)
    item.mark?.let { MarkSign(it) }
}

@Composable
private fun MarkSign(mark: Mark) {
    val palette = LocalPalette.current
    when (mark) {
        Mark.OK -> Sign(Signs.Check, 21.dp, palette.ok)
        Mark.WARNING -> Sign(Signs.Warning, 21.dp, palette.warn)
        Mark.FAILED -> Sign(Signs.Warning, 21.dp, palette.danger)
        Mark.BUSY -> Spinner(21.dp, palette.secondary)
        Mark.NEXT -> Sign(Signs.Next, 15.dp, palette.secondary)
    }
}
