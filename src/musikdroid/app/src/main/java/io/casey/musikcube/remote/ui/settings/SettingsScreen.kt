package io.casey.musikcube.remote.ui.settings

import io.casey.musikcube.remote.ui.navigation.Destination

import android.content.SharedPreferences
import android.text.TextUtils
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import io.casey.musikcube.remote.ui.shared.extension.titleEllipsizeMode
import androidx.compose.foundation.background
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.stringArrayResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import androidx.core.content.edit
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewmodel.compose.viewModel
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.PlayerWrapper
import io.casey.musikcube.remote.ui.settings.constants.Prefs.Default
import io.casey.musikcube.remote.ui.settings.constants.Prefs.Key

/* holds pending edits for one settings visit. reads fall back to saved preferences,
and `save()` writes only the edited keys. */
internal class SettingsDraft : ViewModel() {
    private val choices = mutableStateMapOf<String, Int>()
    private val switches = mutableStateMapOf<String, Boolean>()

    fun getInt(key: String, default: Int) = choices[key] ?: preferences().getInt(key, default)

    fun getBoolean(key: String, default: Boolean) = switches[key] ?: preferences().getBoolean(key, default)

    fun setInt(key: String, value: Int) {
        choices[key] = value
    }

    fun setBoolean(key: String, value: Boolean) {
        switches[key] = value
    }

    fun save(connection: ConnectionEditor) {
        val write: SharedPreferences.Editor.() -> Unit = {
            choices.forEach { (key, value) -> putInt(key, value) }
            switches.forEach { (key, value) -> putBoolean(key, value) }
        }
        if (connection.valid && connection.changed) {
            connection.connect(write)
        } else {
            preferences().edit {
                if (connection.selectedProfile.isNotEmpty()) {
                    putString(Key.ACTIVE_PROFILE, connection.selectedProfile)
                }
                write()
            }
            if (choices.keys.any { it in listOf(Key.TRANSCODER_BITRATE_INDEX, Key.TRANSCODER_FORMAT_INDEX, Key.DISK_CACHE_SIZE_INDEX) }) {
                Application.appComponent.streamProxy().reload()
            }
        }
        if (switches[Key.SOFTWARE_VOLUME] == false) { PlayerWrapper.setVolume(1.0f) }
    }
}

@Composable
internal fun SettingsSaveAction(onClose: () -> Unit) {
    val connection = viewModel<ConnectionEditor>()
    val draft = viewModel<SettingsDraft>()
    val enabled = connection.valid || (connection.host.isBlank() && preferences().getString(Key.ADDRESS, "").isNullOrBlank())
    TextButton(enabled = enabled, onClick = {
        draft.save(connection)
        onClose()
    }) { Text(stringResource(R.string.button_save)) }
}

@Composable
internal fun SettingsScreen(open: (Destination) -> Unit) {
    val draft = viewModel<SettingsDraft>()

    Column(
        modifier = Modifier.fillMaxSize().verticalScroll(rememberScrollState())
            .padding(horizontal = 12.dp, vertical = 6.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        SettingsSection(R.string.edit_connection_info) {
            ConnectionFields(viewModel())
        }

        SettingsSection(R.string.settings_streaming) {
            Choice(draft, R.string.settings_transcoder_bitrate, R.array.transcode_bitrate_array,
                Key.TRANSCODER_BITRATE_INDEX, Default.TRANSCODER_BITRATE_INDEX)

            Choice(draft, R.string.settings_transcoder_format, R.array.transcode_format_array,
                Key.TRANSCODER_FORMAT_INDEX, Default.TRANSCODER_FORMAT_INDEX)

            Choice(draft, R.string.settings_cache_size, R.array.disk_cache_array,
                Key.DISK_CACHE_SIZE_INDEX, Default.DISK_CACHE_SIZE_INDEX)
        }

        SettingsSection(R.string.settings_appearance) {
            val themes = stringArrayResource(R.array.theme_modes).asList()
            val theme = draft.getInt(Key.THEME_MODE, ThemeMode.System.ordinal).coerceIn(themes.indices)
            Choice(R.string.settings_theme, themes, theme) { draft.setInt(Key.THEME_MODE, it) }

            AccentHuePicker()

            val scale = rememberUiScalePercent()
            Choice(R.string.settings_ui_scale, scaleOptions.map { "$it%" }, scaleOptions.indexOf(scale)) { index ->
                preferences().edit { putInt(Key.UI_SCALE_PERCENT, scaleOptions[index]) }
            }

            Choice(draft, R.string.title_ellipsis_mode, R.array.title_ellipsis_mode_array,
                Key.TITLE_ELLIPSIS_MODE_INDEX, Default.TITLE_ELLIPSIS_SIZE_INDEX)
        }

        SettingsSection(R.string.settings_advanced) {
            Toggle(draft, R.string.settings_enable_album_art, Key.LASTFM_ENABLED, Default.LASTFM_ENABLED)

            Toggle(draft, R.string.settings_transfer_to_server_on_disconnect,
                Key.TRANSFER_TO_SERVER_ON_HEADSET_DISCONNECT, Default.TRANSFER_TO_SERVER_ON_HEADSET_DISCONNECT)

            Toggle(draft, R.string.settings_enable_software_volume, Key.SOFTWARE_VOLUME, Default.SOFTWARE_VOLUME)

            TextButton(onClick = { open(Destination.Diagnostics) }) {
                Text(stringResource(R.string.diagnostics_title))
            }

            TextButton(onClick = { open(Destination.RemoteSettings) }) {
                Text(stringResource(R.string.remote_settings_title))
            }
        }
    }
}

@Composable
private fun SettingsSection(title: Int, content: @Composable () -> Unit) {
    Column(
        Modifier.fillMaxWidth()
            .clip(MaterialTheme.shapes.medium)
            .background(MaterialTheme.colorScheme.onSurface.copy(alpha = 0.05f)),
    ) {
        Text(
            stringResource(title),
            modifier = Modifier.fillMaxWidth()
                .background(MaterialTheme.colorScheme.onSurface.copy(alpha = 0.06f))
                .padding(vertical = 2.dp),
            textAlign = TextAlign.Center,
            style = MaterialTheme.typography.titleMedium,
            fontWeight = FontWeight.Bold,
        )
        Column(Modifier.padding(start = 12.dp, end = 12.dp, top = 4.dp, bottom = 6.dp)) {
            content()
        }
    }
}

@Composable
private fun Choice(draft: SettingsDraft, label: Int, array: Int, key: String, default: Int) {
    val entries = stringArrayResource(array)
    val selected = draft.getInt(key, default).coerceIn(entries.indices)
    Choice(label, entries.asList(), selected) { draft.setInt(key, it) }
}

private const val defaultScalePercent = 100
private val scaleOptions = listOf(85, 90, 95, defaultScalePercent, 105, 110, 115, 120, 125)

@Composable
internal fun rememberUiScalePercent(): Int = rememberPreference(Key.UI_SCALE_PERCENT) { prefs ->
    prefs.getInt(Key.UI_SCALE_PERCENT, defaultScalePercent).takeIf { it in scaleOptions } ?: defaultScalePercent
}

@Composable
private fun Choice(label: Int, entries: List<String>, selected: Int, select: (Int) -> Unit) {
    var expanded by remember { mutableStateOf(false) }

    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(label), Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
        Box {
            TextButton(onClick = { expanded = true }) { Text(entries[selected]) }

            DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
                entries.forEachIndexed { index, entry ->
                    DropdownMenuItem(text = { Text(entry) }, onClick = {
                        select(index)
                        expanded = false
                    })
                }
            }
        }
    }
}

@Composable
private fun Toggle(draft: SettingsDraft, label: Int, key: String, default: Boolean) {
    val checked = draft.getBoolean(key, default)
    SettingCheckbox(label, checked) { draft.setBoolean(key, it) }
}

@Composable
internal fun SettingCheckbox(label: Int, checked: Boolean, enabled: Boolean = true, change: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = 36.dp).toggleable(
        value = checked, enabled = enabled, role = Role.Checkbox, onValueChange = change,
    ), verticalAlignment = Alignment.CenterVertically) {
        Checkbox(checked = checked, enabled = enabled, onCheckedChange = null)
        Spacer(Modifier.width(8.dp))
        Text(stringResource(label))
    }
}

internal val LocalTitleOverflow = compositionLocalOf { TextOverflow.Ellipsis }

@Composable
internal fun rememberTitleOverflow(): TextOverflow {
    return rememberPreference(Key.TITLE_ELLIPSIS_MODE_INDEX) { prefs ->
        when (titleEllipsizeMode(prefs)) {
            TextUtils.TruncateAt.START -> TextOverflow.StartEllipsis
            TextUtils.TruncateAt.MIDDLE -> TextOverflow.MiddleEllipsis
            else -> TextOverflow.Ellipsis
        }
    }
}

private enum class ThemeMode { System, Light, Dark }

@Composable
internal fun useDarkTheme(): Boolean {
    val mode = rememberPreference(Key.THEME_MODE) { prefs ->
        ThemeMode.entries.getOrNull(prefs.getInt(Key.THEME_MODE, ThemeMode.System.ordinal)) ?: ThemeMode.System
    }
    return when (mode) {
        ThemeMode.System -> isSystemInDarkTheme()
        ThemeMode.Light -> false
        ThemeMode.Dark -> true
    }
}

@Composable
internal fun <T> rememberPreference(key: String, read: (SharedPreferences) -> T): T {
    val prefs = preferences()
    var value by remember(prefs, key) { mutableStateOf(read(prefs)) }
    DisposableEffect(prefs, key) {
        val listener = SharedPreferences.OnSharedPreferenceChangeListener { _, changed ->
            if (changed == key || changed == null) { value = read(prefs) }
        }
        prefs.registerOnSharedPreferenceChangeListener(listener)
        value = read(prefs)
        onDispose { prefs.unregisterOnSharedPreferenceChangeListener(listener) }
    }
    return value
}
