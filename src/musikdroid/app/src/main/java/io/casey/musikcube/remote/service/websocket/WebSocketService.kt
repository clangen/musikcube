package io.casey.musikcube.remote.service.websocket

import android.content.*
import android.content.Context.CONNECTIVITY_SERVICE
import android.net.Network
import android.net.ConnectivityManager
import android.os.Handler
import android.os.Looper
import android.os.Message
import android.util.Log
import com.neovisionaries.ws.client.*
import io.casey.musikcube.remote.BuildConfig
import io.casey.musikcube.remote.service.websocket.model.IEnvironment
import io.casey.musikcube.remote.service.websocket.model.impl.remote.RemoteEnvironment
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import io.casey.musikcube.remote.ui.shared.extension.getString
import io.casey.musikcube.remote.ui.shared.util.NetworkUtil
import io.casey.musikcube.remote.util.Preconditions
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.net.URI
import java.util.*
import java.io.IOException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

class WebSocketService constructor(private val context: Context) {
    interface Client {
        fun onStateChanged(newState: State, oldState: State)
        fun onMessageReceived(message: SocketMessage)
        fun onInvalidPassword()
    }

    enum class State {
        Connecting,
        Connected,
        Disconnected
    }

    private val handler = Handler(Looper.getMainLooper()) { message: Message ->
        var result = false
        if (message.what == MESSAGE_RECEIVED) {
            val msg = message.obj as SocketMessage
            val pending = pendingRequests.remove(msg.id)
            val error = msg.getStringOption("error").ifEmpty {
                if (msg.getBooleanOption("success", true)) "" else "request failed (code ${msg.getIntOption("error_code")})"
            }

            if (error.isNotEmpty()) {
                pending?.reply?.completeExceptionally(IOException(error))
            } else if (pending != null) {
                pending.reply.complete(msg)
            } else {
                for (client in clients) {
                    client.onMessageReceived(msg)
                }
            }

            result = true
        }
        else if (message.what == MESSAGE_AUTO_RECONNECT) {
            if (state == State.Disconnected && autoReconnect) {
                reconnect()
            }
        }
        else if (message.what == MESSAGE_SCHEDULE_PING) {
            ping()
        }
        else if (message.what == MESSAGE_PING_TIMEOUT) {
            if (DISCONNECT_ON_PING_TIMEOUT) {
                removeInternalCallbacks()
                disconnect(state == State.Connected || autoReconnect)
            }
        }

        result
    }

    private class PendingRequest(val client: Client, val intercepted: Boolean) {
        val reply = CompletableDeferred<SocketMessage>()
    }

    private val prefs: SharedPreferences = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
    private var socket: WebSocket? = null
    private val clients = HashSet<Client>()
    private val pendingRequests = HashMap<String, PendingRequest>()
    private var autoReconnect = false
    private val connectivity = context.getSystemService(CONNECTIVITY_SERVICE) as ConnectivityManager
    private var networkCallback: ConnectivityManager.NetworkCallback? = null
    private var thread: ConnectThread? = null

    private class Interceptor(
        val matches: (SocketMessage) -> Boolean,
        val respond: suspend (SocketMessage) -> SocketMessage,
    )

    private val interceptors = mutableListOf<Interceptor>()

    var environment: IEnvironment = RemoteEnvironment()
        private set

    var state = State.Disconnected
        private set(newState) {
            Preconditions.throwIfNotOnMainThread()

            Log.d(TAG, "state=$newState")

            if (newState == State.Disconnected) {
                environment = RemoteEnvironment()
            }

            if (state != newState) {
                val old = state
                field = newState

                for (client in clients) {
                    client.onStateChanged(newState, old)
                }
            }
        }

    internal fun addInterceptor(
        matches: (SocketMessage) -> Boolean,
        respond: suspend (SocketMessage) -> SocketMessage,
    ) {
        Preconditions.throwIfNotOnMainThread()
        interceptors.add(Interceptor(matches, respond))
    }

    fun addClient(client: Client) {
        Preconditions.throwIfNotOnMainThread()

        if (!clients.contains(client)) {
            clients.add(client)

            if (clients.size >= 0 && state == State.Disconnected) {
                observeNetwork()
                reconnect()
            }

            handler.removeCallbacks(autoDisconnectRunnable)
            client.onStateChanged(state, state)
        }
    }

    fun removeClient(client: Client) {
        Preconditions.throwIfNotOnMainThread()

        if (clients.remove(client)) {
            cancelMessages(client)

            if (clients.size == 0) {
                stopObservingNetwork()
                handler.postDelayed(autoDisconnectRunnable, AUTO_DISCONNECT_DELAY_MILLIS)
            }
        }
    }

    fun hasClient(client: Client): Boolean {
        Preconditions.throwIfNotOnMainThread()
        return clients.contains(client)
    }

    fun reconnect() {
        Preconditions.throwIfNotOnMainThread()
        autoReconnect = true
        connectIfNotConnected()
    }

    fun disconnect() {
        disconnect(false) /* don't auto-reconnect */
    }

    internal val connectedEndpoint: URI?
        get() = if (state == State.Connected) socket?.getURI() else null

    internal val connectedLibraryId: String?
        get() = if (state == State.Connected) environment.libraryId else null

    val supportsRemotePlayback: Boolean
        get() = state == State.Connected && environment.apiVersion >= MINIMUM_PLAYBACK_API_VERSION

    fun shouldUpgrade(): Boolean {
        return environment.apiVersion > SUPPORTED_API_VERSION
    }

    private fun ping() {
        if (state == State.Connected) {
            removeInternalCallbacks()

            handler.removeMessages(MESSAGE_PING_TIMEOUT)
            handler.sendEmptyMessageDelayed(MESSAGE_PING_TIMEOUT, PING_INTERVAL_MILLIS)

            val ping = SocketMessage.Builder.request(Messages.Request.Ping).build()

            CoroutineScope(Dispatchers.Main.immediate).launch {
                try {
                    request(ping, INTERNAL_CLIENT)
                } catch (error: IOException) {
                    return@launch
                }
                handler.removeMessages(MESSAGE_PING_TIMEOUT)
                handler.sendEmptyMessageDelayed(MESSAGE_SCHEDULE_PING, PING_INTERVAL_MILLIS)
            }
        }
    }

    fun cancelMessages(client: Client) {
        Preconditions.throwIfNotOnMainThread()
        failRequests { it.client === client }
    }

    /* commands without a reply have no pending registration. */
    fun send(message: SocketMessage) {
        Preconditions.throwIfNotOnMainThread()
        openSocket()?.sendText(message.toString())
    }

    private fun openSocket(): WebSocket? {
        val current = socket ?: return null
        if (!current.isOpen) {
            disconnect(true)
            return null
        }
        return current
    }

    internal suspend fun request(message: SocketMessage, client: Client): SocketMessage =
        withContext(Dispatchers.Main.immediate) {
            require(client === INTERNAL_CLIENT || client in clients) { "client not registered" }
            check(message.id !in pendingRequests) { "request already pending" }
            val local = interceptors.firstOrNull { it.matches(message) }
            val intercepted = local != null
            val pending = PendingRequest(client, intercepted)
            pendingRequests[message.id] = pending

            try {
                withTimeoutOrNull(REQUEST_TIMEOUT_MILLIS) {
                    if (intercepted) {
                        val worker = launch {
                            try {
                                pending.reply.complete(local.respond(message))
                            } catch (error: Exception) {
                                pending.reply.completeExceptionally(error)
                            }
                        }
                        try {
                            pending.reply.await()
                        } finally {
                            worker.cancel()
                        }
                    } else {
                        val connection = openSocket() ?: throw IOException("socket not connected")
                        connection.sendText(message.toString())
                        pending.reply.await()
                    }
                } ?: throw IOException("request timed out")
            } finally {
                pendingRequests.remove(message.id, pending)
            }
        }

    fun hasValidConnection(): Boolean {
        val address = prefs.getString(Prefs.Key.ADDRESS) ?: ""
        val port = prefs.getInt(Prefs.Key.MAIN_PORT, -1)
        return address.isNotBlank() && port in 1..65535
    }

    private fun disconnect(autoReconnect: Boolean) {
        Preconditions.throwIfNotOnMainThread()

        thread?.let { attempt ->
            socket?.removeListener(attempt.listener)
            attempt.interrupt()
        }
        thread = null

        this.autoReconnect = autoReconnect

        socket?.disconnect()
        socket = null

        removeNonInterceptedCallbacks()
        state = State.Disconnected

        if (autoReconnect) {
            handler.sendEmptyMessageDelayed(
                MESSAGE_AUTO_RECONNECT,
                AUTO_RECONNECT_INTERVAL_MILLIS)
        }
        else {
            handler.removeMessages(MESSAGE_AUTO_RECONNECT)
        }
    }

    private fun removeNonInterceptedCallbacks() =
        failRequests { !it.intercepted }

    private fun removeInternalCallbacks() =
        failRequests { it.client === INTERNAL_CLIENT }

    private fun failRequests(predicate: (PendingRequest) -> Boolean) {
        /* resuming a caller can send a new request before this function returns. */
        val removed = pendingRequests.values.filter(predicate)
        pendingRequests.values.removeAll(removed.toSet())
        removed.forEach { it.reply.completeExceptionally(IOException("request canceled")) }
    }

    private fun connectIfNotConnected() {
        if (state == State.Disconnected && hasValidConnection()) {
            disconnect(autoReconnect)
            handler.removeMessages(MESSAGE_AUTO_RECONNECT)

            if (clients.size > 0) {
                handler.removeCallbacks(autoDisconnectRunnable)
                state = State.Connecting
                thread = ConnectThread()
                thread?.start()
            }
        }
    }

    private fun observeNetwork() {
        stopObservingNetwork()

        val callback = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) {
                if (networkCallback === this && autoReconnect) {
                    connectIfNotConnected()
                }
            }
        }
        connectivity.registerDefaultNetworkCallback(callback, handler)
        networkCallback = callback
        handler.postDelayed(autoReconnectFailsafeRunnable, AUTO_CONNECT_FAILSAFE_DELAY_MILLIS)
    }

    private fun stopObservingNetwork() {
        handler.removeCallbacks(autoReconnectFailsafeRunnable)
        networkCallback?.let { connectivity.unregisterNetworkCallback(it) }
        networkCallback = null
    }

    private val autoReconnectFailsafeRunnable = object: Runnable {
        override fun run() {
            if (autoReconnect && state == State.Disconnected) {
                reconnect()
            }
        }
    }

    private val autoDisconnectRunnable = object: Runnable {
        override fun run() {
            disconnect()
        }
    }

    private inner class ConnectThread : Thread() {
        val listener = object : WebSocketAdapter() {
            override fun onTextMessage(websocket: WebSocket, text: String) {
                val message = SocketMessage.create(text) ?: return
                handler.post {
                    if (thread !== this@ConnectThread) {
                        websocket.disconnect()
                    }
                    else if (message.name == Messages.Request.Authenticate.toString()) {
                        if (this@WebSocketService.state == WebSocketService.State.Connecting && message.getBooleanOption("authenticated")) {
                            socket = websocket
                            environment = RemoteEnvironment(message.getJsonObjectOption("environment") ?: JSONObject())
                            this@WebSocketService.state = WebSocketService.State.Connected
                            ping()
                        }
                    }
                    else if (socket === websocket) {
                        handler.dispatchMessage(Message.obtain(handler, MESSAGE_RECEIVED, message))
                    }
                }
            }

            override fun onDisconnected(websocket: WebSocket, serverCloseFrame: WebSocketFrame?,
                                        clientCloseFrame: WebSocketFrame?, closedByServer: Boolean) {
                connectionFailed(serverCloseFrame?.closeCode == WEBSOCKET_FLAG_POLICY_VIOLATION)
            }
        }

        private fun connectionFailed(invalidPassword: Boolean) {
            handler.post {
                if (thread === this) {
                    disconnect(!invalidPassword)
                    if (invalidPassword) {
                        clients.toList().forEach { it.onInvalidPassword() }
                    }
                }
            }
        }

        override fun run() {
            var socket: WebSocket?

            try {
                val factory = WebSocketFactory()

                if (prefs.getBoolean(Prefs.Key.CERT_VALIDATION_DISABLED, Prefs.Default.CERT_VALIDATION_DISABLED)) {
                    NetworkUtil.disableCertificateValidation(factory)
                }

                val protocol = if (prefs.getBoolean(Prefs.Key.SSL_ENABLED, Prefs.Default.SSL_ENABLED)) "wss" else "ws"

                val host = String.format(
                        Locale.ENGLISH,
                        "%s://%s:%d",
                        protocol,
                        prefs.getString(Prefs.Key.ADDRESS, Prefs.Default.ADDRESS),
                        prefs.getInt(Prefs.Key.MAIN_PORT, Prefs.Default.MAIN_PORT))

                socket = factory.createSocket(host, CONNECTION_TIMEOUT_MILLIS)
                socket?.addListener(listener)

                socket.addExtension(WebSocketExtension.PERMESSAGE_DEFLATE)

                socket.connect()
                socket.pingInterval = PING_INTERVAL_MILLIS

                /* authenticate */
                val auth = SocketMessage.Builder
                    .request(Messages.Request.Authenticate)
                    .addOption("password", prefs.getString(Prefs.Key.PASSWORD, Prefs.Default.PASSWORD)!!)
                    .build()
                    .toString()

                socket.sendText(auth)
            }
            catch (ex: Exception) {
                connectionFailed(false)
            }
        }
    }

    companion object {
        private const val TAG = "WebSocketService"

        private const val AUTO_RECONNECT_INTERVAL_MILLIS = 2000L
        private const val REQUEST_TIMEOUT_MILLIS = 30000L
        private const val CONNECTION_TIMEOUT_MILLIS = 5000
        private const val PING_INTERVAL_MILLIS = 3500L
        private const val AUTO_CONNECT_FAILSAFE_DELAY_MILLIS = 2000L
        private const val AUTO_DISCONNECT_DELAY_MILLIS = 10000L
        private const val WEBSOCKET_FLAG_POLICY_VIOLATION = 1008
        internal const val MINIMUM_PLAYBACK_API_VERSION = 22
        private const val SUPPORTED_API_VERSION = 23

        private const val MESSAGE_BASE = 0xcafedead.toInt()
        private const val MESSAGE_RECEIVED = MESSAGE_BASE + 1
        private const val MESSAGE_AUTO_RECONNECT = MESSAGE_BASE + 3
        private const val MESSAGE_SCHEDULE_PING = MESSAGE_BASE + 4
        private const val MESSAGE_PING_TIMEOUT = MESSAGE_BASE + 5

        private val DISCONNECT_ON_PING_TIMEOUT = !BuildConfig.DEBUG

        private val INTERNAL_CLIENT = object : Client {
            override fun onStateChanged(newState: State, oldState: State) {}
            override fun onMessageReceived(message: SocketMessage) {}
            override fun onInvalidPassword() {}
        }
    }
}
