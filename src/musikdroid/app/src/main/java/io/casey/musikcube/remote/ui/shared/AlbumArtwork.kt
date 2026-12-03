package io.casey.musikcube.remote.ui.shared

import android.graphics.Bitmap
import android.graphics.drawable.Drawable
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.unit.Dp
import com.bumptech.glide.Glide
import com.bumptech.glide.request.target.CustomTarget
import com.bumptech.glide.request.transition.Transition
import io.casey.musikcube.remote.R

@Composable
internal fun AlbumArtwork(url: String?, size: Dp, modifier: Modifier = Modifier) {
    val pixels = with(LocalDensity.current) { size.roundToPx().coerceAtLeast(1) }
    Artwork(rememberAlbumArtwork(url, pixels), size, modifier)
}

@Composable
internal fun rememberAlbumArtwork(url: String?, pixels: Int): ImageBitmap? {
    val context = LocalContext.current
    var image by remember(url, pixels) { mutableStateOf<ImageBitmap?>(null) }

    if (url != null) {
        DisposableEffect(url, pixels, context) {
            val requests = Glide.with(context)
            val target = object : CustomTarget<Bitmap>(pixels, pixels) {
                override fun onResourceReady(resource: Bitmap, transition: Transition<in Bitmap>?) {
                    image = resource.asImageBitmap()
                }

                override fun onLoadCleared(placeholder: Drawable?) {
                    image = null
                }
            }
            requests.asBitmap().load(url).centerCrop().into(target)
            onDispose { requests.clear(target) }
        }
    }

    return image
}

@Composable
internal fun Artwork(image: ImageBitmap?, size: Dp, modifier: Modifier = Modifier) {
    Box(
        modifier.size(size).clip(MaterialTheme.shapes.small)
            .background(MaterialTheme.colorScheme.onSurface.copy(alpha = 0.04f).compositeOver(MaterialTheme.colorScheme.surface)),
        contentAlignment = Alignment.Center,
    ) {
        val cover = image
        if (cover != null) {
            Image(cover, contentDescription = null, modifier = Modifier.fillMaxSize(),
                contentScale = ContentScale.Crop)
        } else {
            Icon(
                painterResource(R.drawable.ic_art_placeholder),
                contentDescription = null,
                modifier = Modifier.size(size * 0.45f),
                tint = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}
