package io.casey.musikcube.remote.ui.settings

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.system.SystemService
import io.casey.musikcube.remote.ui.shared.util.Duration
import kotlinx.coroutines.delay

@Composable
internal fun DiagnosticsScreen() {
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    val nanos by produceState(System.nanoTime(), lifecycle) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while (true) {
                value = System.nanoTime()
                delay(1000)
            }
        }
    }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Text(stringResource(R.string.diagnostics_app_runtime,
            Duration.formatWithHours((nanos - Application.startTimeNanos) / 1_000_000_000.0)))
        Text(stringResource(R.string.diagnostics_wakelock_runtime, Duration.formatWithHours(SystemService.wakeLockTime)))
        Text(stringResource(R.string.diagnostics_wakelock_acquired, SystemService.isWakeLockActive.toString()))
        Text(stringResource(R.string.diagnostics_system_service, SystemService.state.toString().lowercase()))
    }
}
