package io.casey.musikcube.remote.ui.browse

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R

import io.casey.musikcube.remote.ui.appshell.PageToolbar
import io.casey.musikcube.remote.ui.appshell.ToolbarTitle

@Composable
internal fun BrowseToolbar(
    filter: String?,
    onFilter: (String) -> Unit,
    onBack: () -> Unit,
    settingsAction: @Composable () -> Unit,
) {
    val filterFocus = remember { FocusRequester() }
    val keyboard = LocalSoftwareKeyboardController.current
    var requestKeyboard by remember { mutableStateOf(false) }
    LaunchedEffect(filter != null, requestKeyboard) {
        if (filter != null && requestKeyboard) {
            filterFocus.requestFocus()
            keyboard?.show()
            requestKeyboard = false
        }
    }
    PageToolbar(onBack = onBack, title = {
        if (filter == null) {
            ToolbarTitle(R.string.app_name)
        } else {
            val hint = stringResource(R.string.search_hint)
            BasicTextField(
                value = filter,
                onValueChange = onFilter,
                singleLine = true,
                textStyle = MaterialTheme.typography.titleMedium.copy(color = MaterialTheme.colorScheme.onSurface),
                cursorBrush = SolidColor(MaterialTheme.colorScheme.primary),
                modifier = Modifier.fillMaxWidth().focusRequester(filterFocus)
                    .semantics { contentDescription = hint },
                decorationBox = { field ->
                    Box {
                        if (filter.isEmpty()) {
                            Text(hint, style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                        field()
                    }
                },
            )
        }
    }, actions = {
        if (filter == null) {
            IconButton(onClick = {
                onFilter("")
                requestKeyboard = true
            }) {
                Icon(
                    painterResource(R.drawable.ic_search),
                    stringResource(R.string.nav_search),
                    modifier = Modifier.size(22.dp),
                    tint = LocalContentColor.current,
                )
            }
        }
        settingsAction()
    })
}
