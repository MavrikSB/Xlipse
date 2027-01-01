// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel

import android.content.res.Resources
import dev.idroid.panel.ui.ChoiceItem
import dev.idroid.panel.ui.CustomItem
import dev.idroid.panel.ui.NoteItem
import dev.idroid.panel.ui.RowItem
import java.text.Normalizer
import java.util.Locale

internal class SettingsSearch(private val a: SettingsActivity) {
    class Row(val page: Pages, val title: String, val place: String, internal val names: String, internal val words: String)

    private val languages: List<Resources> by lazy {
        (AppLanguage.TAGS.filter { it.isNotEmpty() } + ANDROIDS).map { AppLanguage.wrap(a, it).resources }
    }
    private val folded = HashMap<Int, String>()

    fun index(): List<Row> = Pages.entries.flatMap { entry ->
        val page = entry.make(a)
        if (!page.available) return@flatMap emptyList()
        val sections = page.sections()
        val place = a.getString(page.title)
        fun all(text: CharSequence?): String {
            if (text.isNullOrEmpty()) return ""
            return fold(text.toString()) + page.sources[text.toString()]?.let { "\n" + everywhere(it) }.orEmpty()
        }
        val name = fold(place) + "\n" + everywhere(page.title)
        val rows = sections.flatMap { section ->
            val around = name + "\n" + all(section.header) + "\n" + all(section.footer)
            section.items.filter { it !is NoteItem && (entry != Pages.MAIN || (it as? RowItem)?.action == true) }.map { item ->
                val names = all(item.title) + "\n" + fold(item.keywords)
                val set = when (item) {
                    is ChoiceItem -> listOf(item.value, item.note) + item.options().flatMap { listOf(it.label, it.detail) }
                    is RowItem -> listOf(item.value, item.detail)
                    is CustomItem -> item.texts
                    else -> emptyList()
                }
                Row(entry, item.title, place, names, names + "\n" + around + "\n" + set.joinToString("\n") { all(it) })
            }
        }
        if (entry == Pages.MAIN) rows else listOf(Row(entry, place, a.getString(R.string.settings_title), name, name)) + rows
    }

    private fun everywhere(id: Int) = folded.getOrPut(id) { fold(languages.joinToString("\n") { it.getString(id) }) }

    companion object {
        private val ANDROIDS = listOf("ar", "ko", "ru", "zh-Hant")

        private const val MOST = 40

        fun find(index: List<Row>, query: String): List<Row> {
            val wanted = fold(query).split(' ').filter { it.isNotEmpty() }
            return index.filter { row -> wanted.all { it in row.words } }
                .sortedBy { row -> if (wanted.all { it in fold(row.title) }) 0 else if (wanted.all { it in row.names }) 1 else 2 }
                .take(MOST)
        }

        fun fold(s: String): String = Normalizer.normalize(s, Normalizer.Form.NFD).replace(MARKS, "")
            .replace('\u0131', 'i').lowercase(Locale.ROOT)

        private val MARKS = Regex("\\p{M}+")
    }
}
