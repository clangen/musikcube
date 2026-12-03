package io.casey.musikcube.remote.ui.settings

import android.content.Context
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.core.content.edit
import androidx.lifecycle.ViewModel
import androidx.lifecycle.compose.LifecycleStartEffect
import androidx.lifecycle.viewmodel.compose.viewModel
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.websocket.SocketMessage
import io.casey.musikcube.remote.service.websocket.WebSocketService
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import androidx.lifecycle.viewModelScope
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.casey.musikcube.remote.ui.settings.model.Connection
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.flowOn
import kotlinx.coroutines.flow.onEach
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.net.URI

internal fun preferences() = Application.instance.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)

@Composable
internal fun connectionStatus(): String {
    val service = Application.appComponent.webSocketService()
    var state by remember { mutableStateOf(service.state) }
    var passwordRejected by remember { mutableStateOf(false) }
    LifecycleStartEffect(service) {
        val client = object : WebSocketService.Client {
            override fun onMessageReceived(message: SocketMessage) {}
            override fun onInvalidPassword() { passwordRejected = true }
            override fun onStateChanged(newState: WebSocketService.State, oldState: WebSocketService.State) {
                state = newState
                if (newState == WebSocketService.State.Connected) {
                    passwordRejected = false
                }
            }
        }
        service.addClient(client)
        onStopOrDispose { service.removeClient(client) }
    }
    return when {
        passwordRejected -> stringResource(R.string.nav_auth_failed)
        state == WebSocketService.State.Connected ->
            stringResource(R.string.status_connected, preferences().getString(Prefs.Key.ADDRESS, "").orEmpty())
        state == WebSocketService.State.Connecting -> stringResource(R.string.status_connecting)
        service.hasValidConnection() -> stringResource(R.string.status_disconnected)
        else -> stringResource(R.string.nav_no_server)
    }
}

internal enum class ProfileAction { Create, Rename, Delete }

internal class ConnectionEditor : ViewModel() {
    private val prefs = preferences()
    var host by mutableStateOf(prefs.getString(Prefs.Key.ADDRESS, "").orEmpty())
    var serverPort by mutableStateOf(prefs.getInt(Prefs.Key.MAIN_PORT, Prefs.Default.MAIN_PORT).toString())
    var audioPort by mutableStateOf(prefs.getInt(Prefs.Key.AUDIO_PORT, Prefs.Default.AUDIO_PORT).toString())
    var password by mutableStateOf(prefs.getString(Prefs.Key.PASSWORD, "").orEmpty())
    var tls by mutableStateOf(prefs.getBoolean(Prefs.Key.SSL_ENABLED, Prefs.Default.SSL_ENABLED))

    var validateCertificate by mutableStateOf(!prefs.getBoolean(Prefs.Key.CERT_VALIDATION_DISABLED, false))
    var profileAction by mutableStateOf<ProfileAction?>(null)
        private set
    var profileName by mutableStateOf("")
    private var selection by mutableStateOf<String?>(null)
    val selectedProfile get() = selection.orEmpty()
    var profileError by mutableStateOf(false)
        private set
    var saving by mutableStateOf(false)
        private set
    private val db = Application.appComponent.connectionsDb()
    val profiles = db.invalidationTracker.createFlow("Connection").map { db.connectionsDao().query() }
        .flowOn(Dispatchers.IO)
        .onEach { saved ->
            if (selection == null) {
                val matches = saved.filter { profile ->
                    profile.hostname.equals(prefs.getString(Prefs.Key.ADDRESS, ""), ignoreCase = true) &&
                        profile.wssPort == prefs.getInt(Prefs.Key.MAIN_PORT, Prefs.Default.MAIN_PORT) &&
                        profile.httpPort == prefs.getInt(Prefs.Key.AUDIO_PORT, Prefs.Default.AUDIO_PORT) &&
                        profile.password == prefs.getString(Prefs.Key.PASSWORD, "") &&
                        profile.ssl == prefs.getBoolean(Prefs.Key.SSL_ENABLED, Prefs.Default.SSL_ENABLED) &&
                        (!profile.ssl || profile.noValidate == prefs.getBoolean(Prefs.Key.CERT_VALIDATION_DISABLED, false))
                }
                val lastName = prefs.getString(Prefs.Key.ACTIVE_PROFILE, null)
                selection = (matches.find { it.name == lastName } ?: matches.singleOrNull())?.name.orEmpty()
            }
        }

    fun changeHost(value: String) {
        if (!host.equals(value.trim(), ignoreCase = true)) {
            validateCertificate = true
        }
        host = value
    }

    fun select(profile: Connection) {
        selection = profile.name
        host = profile.hostname
        password = profile.password
        audioPort = profile.httpPort.toString()
        serverPort = profile.wssPort.toString()
        tls = profile.ssl
        validateCertificate = !profile.noValidate
        profileError = false
    }

    fun showProfileAction(action: ProfileAction?) {
        if (saving) { return }
        profileAction = action
        profileError = false
        profileName = if (action == ProfileAction.Rename) selectedProfile else ""
    }

    fun saveProfile() {
        val creating = profileAction == ProfileAction.Create
        val value = Connection().also {
            it.name = if (creating) profileName.trim() else selectedProfile
            it.hostname = requireNotNull(address)
            it.password = password
            it.httpPort = audioPort.toInt()
            it.wssPort = serverPort.toInt()
            it.ssl = tls
            it.noValidate = tls && !validateCertificate
        }
        updateProfile(value.name) {
            if (!creating) {
                db.connectionsDao().insert(value)
                true
            } else {
                db.connectionsDao().insertNew(value) != -1L
            }
        }
    }

    fun renameProfile() {
        val before = selectedProfile
        val after = profileName.trim()
        updateProfile(after) { db.connectionsDao().renameIfAvailable(before, after) == 1 }
    }

    fun deleteProfile() {
        val before = selectedProfile
        updateProfile("") {
            db.connectionsDao().delete(before)
            true
        }
    }

    private fun updateProfile(name: String, write: () -> Boolean) {
        if (saving) { return }
        saving = true
        viewModelScope.launch {
            try {
                val success = withContext(Dispatchers.IO) { write() }
                profileError = !success
                if (success) {
                    if (profileAction == ProfileAction.Rename || profileAction == ProfileAction.Delete) {
                        if (prefs.getString(Prefs.Key.ACTIVE_PROFILE, null) == selectedProfile) {
                            prefs.edit { putString(Prefs.Key.ACTIVE_PROFILE, name.ifEmpty { null }) }
                        }
                    }
                    selection = name
                    profileAction = null
                }
            } catch (_: android.database.SQLException) {
                profileError = true
            } finally {
                saving = false
            }
        }
    }

    private val address: String?
        get() {
            val value = host.trim()
            val uri = runCatching { URI("ws", null, value, -1, null, null, null) }.getOrNull()
            return uri?.host?.takeIf { it == value || it == "[$value]" }
        }

    val valid get() = address != null && serverPort.toIntOrNull() in 1..65535 &&
        audioPort.toIntOrNull() in 1..65535

    val changed: Boolean
        get() = address != prefs.getString(Prefs.Key.ADDRESS, "") ||
            serverPort.toIntOrNull() != prefs.getInt(Prefs.Key.MAIN_PORT, Prefs.Default.MAIN_PORT) ||
            audioPort.toIntOrNull() != prefs.getInt(Prefs.Key.AUDIO_PORT, Prefs.Default.AUDIO_PORT) ||
            password != prefs.getString(Prefs.Key.PASSWORD, "") ||
            tls != prefs.getBoolean(Prefs.Key.SSL_ENABLED, Prefs.Default.SSL_ENABLED) ||
            (tls && !validateCertificate) != prefs.getBoolean(Prefs.Key.CERT_VALIDATION_DISABLED, false)

    fun connect(extra: android.content.SharedPreferences.Editor.() -> Unit = {}) {
        require(valid)
        val host = requireNotNull(address)
        prefs.edit {
            putString(Prefs.Key.ACTIVE_PROFILE, selectedProfile.ifEmpty { null })
            putString(Prefs.Key.ADDRESS, host)
            putInt(Prefs.Key.MAIN_PORT, serverPort.toInt())
            putInt(Prefs.Key.AUDIO_PORT, audioPort.toInt())
            putString(Prefs.Key.PASSWORD, password)
            putBoolean(Prefs.Key.SSL_ENABLED, tls)
            putBoolean(Prefs.Key.CERT_VALIDATION_DISABLED, tls && !validateCertificate)
            extra()
        }
        val services = Application.appComponent
        services.streamProxy().reload()
        services.webSocketService().apply {
            disconnect()
            reconnect()
        }
    }
}

@Composable
internal fun ConnectionFields(editor: ConnectionEditor) {
    var confirmDisable by androidx.compose.runtime.saveable.rememberSaveable { mutableStateOf(false) }

    Column(verticalArrangement = Arrangement.spacedBy(1.dp)) {
        ProfilePicker(editor, Modifier.align(Alignment.CenterHorizontally))

        TextField(
            editor.host, editor::changeHost, Modifier.fillMaxWidth(), singleLine = true,
            colors = connectionFieldColors(),
            label = { Text(stringResource(R.string.edit_connection_hostname)) },
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
        )

        PortField(editor.serverPort, { editor.serverPort = it }, R.string.edit_connection_port)

        PortField(editor.audioPort, { editor.audioPort = it }, R.string.edit_connection_http_port)

        TextField(
            editor.password, { editor.password = it }, Modifier.fillMaxWidth(), singleLine = true,
            colors = connectionFieldColors(),
            label = { Text(stringResource(R.string.edit_connection_password)) },
            visualTransformation = PasswordVisualTransformation(),
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
        )

        SettingCheckbox(R.string.settings_use_ssl, editor.tls) { editor.tls = it }

        SettingCheckbox(R.string.settings_disable_cert_validation, !editor.validateCertificate, editor.tls) {
            if (it) { confirmDisable = true } else { editor.validateCertificate = true }
        }

        if (editor.selectedProfile.isNotEmpty()) {
            ProfileActions(editor)
        }

        if (confirmDisable) {
            AlertDialog(
                onDismissRequest = { confirmDisable = false },
                title = { Text(stringResource(R.string.settings_disable_cert_validation_title)) },
                text = { Text(stringResource(R.string.settings_disable_cert_validation_message)) },
                confirmButton = { TextButton(onClick = {
                    editor.validateCertificate = false
                    confirmDisable = false
                }) { Text(stringResource(R.string.button_yes)) } },
                dismissButton = { TextButton(onClick = { confirmDisable = false }) {
                    Text(stringResource(R.string.nav_cancel))
                } },
            )
        }
    }
}

@Composable
private fun connectionFieldColors() = TextFieldDefaults.colors(
    focusedContainerColor = Color.Transparent,
    unfocusedContainerColor = Color.Transparent,
    unfocusedLabelColor = MaterialTheme.colorScheme.onSurface.copy(alpha = .72f),
    unfocusedIndicatorColor = MaterialTheme.colorScheme.onSurface.copy(alpha = .45f),
)

@Composable
private fun PortField(value: String, setValue: (String) -> Unit, label: Int) {
    TextField(value, setValue, Modifier.fillMaxWidth(), singleLine = true,
        colors = connectionFieldColors(),
        label = { Text(stringResource(label)) },
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number))
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ProfilePicker(editor: ConnectionEditor, modifier: Modifier) {
    val profiles by editor.profiles.collectAsStateWithLifecycle(emptyList())
    var expanded by remember { mutableStateOf(false) }
    val selected = editor.selectedProfile

    Box(modifier) {
        OutlinedButton(onClick = { expanded = !expanded }, enabled = !editor.saving) {
            Text(if (selected.isEmpty()) stringResource(R.string.saved_profiles)
                else stringResource(R.string.selected_profile, selected))
            Spacer(Modifier.width(6.dp))
            ExposedDropdownMenuDefaults.TrailingIcon(expanded)
        }

        DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
            profiles.forEach { profile ->
                DropdownMenuItem(text = { Text(profile.name) },
                    trailingIcon = { RadioButton(selected = profile.name == selected, onClick = null) }, onClick = {
                    editor.select(profile)
                    expanded = false
                })
            }
            if (profiles.isNotEmpty()) { HorizontalDivider() }

            DropdownMenuItem(text = { Text(stringResource(R.string.new_profile)) },
                enabled = editor.valid && !editor.saving, onClick = {
                    expanded = false
                    editor.showProfileAction(ProfileAction.Create)
                })

        }
    }

    val action = editor.profileAction
    if (action == null) {
        if (editor.profileError) {
            Text(stringResource(R.string.settings_profile_error), color = MaterialTheme.colorScheme.error)
        }
        return
    }

    val title = when (action) {
        ProfileAction.Create -> R.string.new_profile
        ProfileAction.Rename -> R.string.button_rename
        ProfileAction.Delete -> R.string.button_del
    }
    val name = editor.profileName.trim()
    val available = name.isNotEmpty() && profiles.none { it.name == name }
    AlertDialog(
        onDismissRequest = { editor.showProfileAction(null) },
        title = { Text(stringResource(title)) },
        text = {
            Column {
                if (action == ProfileAction.Delete) {
                    Text(stringResource(R.string.settings_confirm_delete_message, selected))
                } else {
                    OutlinedTextField(editor.profileName, { editor.profileName = it }, singleLine = true,
                        enabled = !editor.saving, label = { Text(stringResource(R.string.connection_name)) })
                }
                if (editor.profileError) {
                    Text(stringResource(R.string.settings_profile_error), color = MaterialTheme.colorScheme.error)
                }
            }
        },
        confirmButton = {
            TextButton(enabled = !editor.saving && (action == ProfileAction.Delete || available), onClick = {
                when (action) {
                    ProfileAction.Create -> editor.saveProfile()
                    ProfileAction.Rename -> editor.renameProfile()
                    ProfileAction.Delete -> editor.deleteProfile()
                }
            }) { Text(stringResource(if (action == ProfileAction.Create) R.string.create_profile else title)) }
        },
        dismissButton = {
            TextButton(enabled = !editor.saving, onClick = { editor.showProfileAction(null) }) {
                Text(stringResource(R.string.nav_cancel))
            }
        },
    )
}

@Composable
private fun ProfileActions(editor: ConnectionEditor) {
    val saveLabel = stringResource(R.string.save_profile, editor.selectedProfile)
    val colors = ButtonDefaults.textButtonColors(
        containerColor = MaterialTheme.colorScheme.surfaceContainerHigh,
        disabledContainerColor = MaterialTheme.colorScheme.surfaceContainer,
    )
    FlowRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally)) {
        TextButton(enabled = !editor.saving, colors = colors, shape = MaterialTheme.shapes.small,
            onClick = { editor.showProfileAction(ProfileAction.Rename) }) {
            Text(stringResource(R.string.button_rename))
        }

        TextButton(enabled = !editor.saving, colors = colors, shape = MaterialTheme.shapes.small,
            onClick = { editor.showProfileAction(ProfileAction.Delete) }) {
            Text(stringResource(R.string.button_del))
        }

        TextButton(
            modifier = Modifier.semantics { contentDescription = saveLabel },
            enabled = editor.valid && !editor.saving,
            colors = colors,
            shape = MaterialTheme.shapes.small,
            onClick = editor::saveProfile,
        ) { Text(stringResource(R.string.button_save)) }
    }
}
