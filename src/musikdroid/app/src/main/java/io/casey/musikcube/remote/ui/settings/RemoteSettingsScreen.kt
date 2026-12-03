package io.casey.musikcube.remote.ui.settings

import kotlinx.coroutines.*
import io.casey.musikcube.remote.ui.metadata.MetadataQueryView
import io.casey.musikcube.remote.ui.metadata.MetadataSession
import io.casey.musikcube.remote.ui.metadata.metadataQuery

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.websocket.model.*

private class ServerSettings(
    val proxy: IMetadataProxy,
    val gain: IGainSettings,
    val outputs: IOutputs,
    val transport: TransportType,
)

@Composable
internal fun RemoteSettingsScreen(openEqualizer: () -> Unit) {
    val page = metadataQuery {
        val proxy = this
        coroutineScope {
            val gain = async { proxy.getGainSettings() }
            val outputs = async { proxy.listOutputDrivers() }
            val transport = proxy.getTransportType()
            listOf(ServerSettings(proxy, gain.await(), outputs.await(), transport))
        }
    }
    MetadataQueryView(page, R.string.library_request_failed) { result ->
        key(result.session) {
            val settings = result.rows.single()
            val proxy = settings.proxy
            var driver by rememberSaveable { mutableStateOf(settings.outputs.selectedDriverName) }
            var device by rememberSaveable { mutableStateOf(settings.outputs.selectedDeviceId) }
            var gain by rememberSaveable { mutableFloatStateOf(settings.gain.preampGain) }
            var mode by rememberSaveable { mutableStateOf(settings.gain.replayGainMode) }
            var transport by rememberSaveable { mutableStateOf(settings.transport) }
            var confirmRebuild by rememberSaveable { mutableStateOf(false) }
            val env = Application.appComponent.webSocketService().environment
            ServerControls(result.session) { run, enabled ->
                Text(stringResource(R.string.remote_settings_version_format,
                    env.serverVersion, env.apiVersion, env.sdkVersion))
                SettingOptions(R.string.remote_settings_output_driver, driver,
                    settings.outputs.outputs.map { it.name }, { it }) {
                    driver = it
                    device = settings.outputs.outputs.first { output -> output.name == it }.devices.firstOrNull()?.id.orEmpty()
                }
                val devices = settings.outputs.outputs.find { it.name == driver }?.devices.orEmpty()
                SettingOptions(R.string.remote_settings_output_device, device, devices.map { it.id },
                    { id -> devices.find { it.id == id }?.name ?: id }) { device = it }
                SettingOptions(R.string.remote_settings_replaygain_mode, mode, ReplayGainMode.entries, { it.rawValue }) { mode = it }
                Text(stringResource(R.string.remote_settings_preamp_gain) + " " +
                    stringResource(R.string.remote_settings_preamp_gain_format, gain))
                GainSlider(gain) { gain = it }
                SettingOptions(R.string.remote_settings_transport_type, transport, TransportType.entries, { it.rawValue }) {
                    transport = it
                }
                Button(enabled = enabled, onClick = {
                    run {
                        supervisorScope {
                            val writes = buildList {
                                if (driver.isNotEmpty()) {
                                    add(async { proxy.setDefaultOutputDriver(driver, device) })
                                }
                                add(async { proxy.updateGainSettings(mode, gain) })
                                add(async { proxy.setTransportType(transport) })
                            }
                            writes.awaitAll().all { it }
                        }
                    }
                }) { Text(stringResource(R.string.button_save)) }
                TextButton(onClick = openEqualizer) { Text(stringResource(R.string.remote_settings_equalizer)) }
                TextButton(enabled = enabled, onClick = { run { proxy.reindexMetadata() } }) {
                    Text(stringResource(R.string.remote_settings_reindex_button))
                }
                TextButton(enabled = enabled, onClick = { confirmRebuild = true }) {
                    Text(stringResource(R.string.remote_settings_rebuild_button))
                }
                if (confirmRebuild) {
                    AlertDialog(onDismissRequest = { confirmRebuild = false },
                        text = { Text(stringResource(R.string.settings_rebuild_confirm)) },
                        confirmButton = { TextButton(onClick = {
                            confirmRebuild = false
                            run { proxy.rebuildMetadata() }
                        }) { Text(stringResource(R.string.remote_settings_rebuild_button)) } },
                        dismissButton = { TextButton(onClick = { confirmRebuild = false }) {
                            Text(stringResource(R.string.nav_cancel))
                        } })
                }
            }
        }
    }
}

@Composable
private fun <T> SettingOptions(
    label: Int, selected: T, options: List<T>, text: (T) -> String, select: (T) -> Unit,
) {
    var expanded by remember { mutableStateOf(false) }
    Box {
        TextButton(enabled = options.isNotEmpty(), onClick = { expanded = true }) {
            Text(stringResource(label) + " " + text(selected))
        }
        DropdownMenu(expanded, { expanded = false }) {
            options.forEach {
                DropdownMenuItem(text = { Text(text(it)) }, onClick = {
                    expanded = false
                    select(it)
                })
            }
        }
    }
}

@Composable
private fun ServerControls(
    session: MetadataSession,
    content: @Composable ((suspend () -> Boolean) -> Unit, Boolean) -> Unit,
) {
    val scope = rememberCoroutineScope()
    var pending by remember { mutableStateOf(false) }
    var status by remember { mutableIntStateOf(0) }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp)) {
        content({ action ->
            if (!pending) {
                pending = true
                status = 0
                scope.launch {
                    try {
                        status = if (session.read(action)) R.string.settings_remote_success else R.string.settings_remote_failure
                    } catch (cancelled: CancellationException) {
                        throw cancelled
                    } catch (error: Exception) {
                        status = R.string.settings_remote_failure
                    } finally {
                        pending = false
                    }
                }
            }
        }, !pending)
        if (pending) { LinearProgressIndicator(Modifier.fillMaxWidth()) }
        if (status != 0) { Text(stringResource(status)) }
    }
}

@Composable
internal fun EqualizerScreen() {
    val page = metadataQuery { listOf(this to getEqualizerSettings()) }
    MetadataQueryView(page, R.string.library_request_failed) { result ->
        key(result.session) {
            val (proxy, eq) = result.rows.single()
            val frequencies = remember(eq) { eq.bands.keys.sorted() }
            var gains by rememberSaveable { mutableStateOf(frequencies.map { eq.bands.getValue(it) }.toDoubleArray()) }
            var on by rememberSaveable { mutableStateOf(eq.enabled) }
            ServerControls(result.session) { run, enabled ->
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text(stringResource(R.string.remote_settings_eq_enabled))
                    Switch(checked = on, onCheckedChange = { on = it })
                }
                frequencies.forEachIndexed { index, hz ->
                    Text(stringResource(R.string.remote_settings_eq_label_format, hz) + " " +
                        stringResource(R.string.remote_settings_eq_value_format, gains[index].toInt()))
                    GainSlider(gains[index].toFloat()) { value ->
                        gains = gains.copyOf().also { it[index] = value.toDouble() }
                    }
                }
                Row {
                    TextButton(onClick = {
                        gains = frequencies.map { eq.bands.getValue(it) }.toDoubleArray()
                        on = eq.enabled
                    }) { Text(stringResource(R.string.button_revert)) }
                    TextButton(onClick = { gains = DoubleArray(frequencies.size) }) {
                        Text(stringResource(R.string.settings_flat_eq))
                    }
                    Button(enabled = enabled, onClick = {
                        run { proxy.updateEqualizerSettings(on, gains.toTypedArray()) }
                    }) { Text(stringResource(R.string.button_save)) }
                }
            }
        }
    }
}

@Composable
private fun GainSlider(value: Float, onValueChange: (Float) -> Unit) {
    val range = -20f..20f
    val state = remember { SliderState(value.coerceIn(range), trackRange = range) }
    state.value = value.coerceIn(range)
    Slider(state = state, onValueChange = onValueChange, onValueChangeFinished = {})
}
