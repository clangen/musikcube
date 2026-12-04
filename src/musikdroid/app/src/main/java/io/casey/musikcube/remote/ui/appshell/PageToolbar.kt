package io.casey.musikcube.remote.ui.appshell

import androidx.annotation.StringRes
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.sp
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.ui.settings.LocalTitleOverflow

@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun PageToolbar(
    title: @Composable () -> Unit,
    onBack: (() -> Unit)? = null,
    actions: @Composable () -> Unit = {},
) {
    TopAppBar(
        expandedHeight = 52.dp,
        title = { ProvideTextStyle(LocalTextStyle.current.copy(fontSize = 20.sp), title) },
        navigationIcon = {
            if (onBack != null) {
                IconButton(onClick = onBack) {
                    Icon(painterResource(R.drawable.ic_back), stringResource(R.string.nav_back))
                }
            }
        },
        actions = { actions() },
    )
}

@Composable
internal fun ToolbarTitle(@StringRes label: Int) {
    Text(stringResource(label), maxLines = 1, overflow = LocalTitleOverflow.current)
}
