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
import io.reactivex.Observable
import io.reactivex.subjects.ReplaySubject
import org.json.JSONObject
import java.net.URI
import java.util.*
import java.util.concurrent.CancellationException
import java.util.concurrent.atomic.AtomicLong

class WebSocketService constructor(private val context: Context) {
    interface Client {
        fun onStateChanged(newState: State, oldState: State)
        fun onMessageReceived(message: SocketMessage)
        fun onInvalidPassword()
    }

    interface Responder {
        fun respond(response: SocketMessage)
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
            var dispatched = false

            /* registered callback for THIS message */
            val mdr = messageCallbacks.remove(msg.id)
            val error = msg.getStringOption("error").ifEmpty {
                if (msg.getBooleanOption("success", true)) "" else "request failed (code ${msg.getIntOption("error_code")})"
            }

            if (error.isNotEmpty()) {
                mdr?.error?.let {
                    it.invoke(error)
                    dispatched = true
                }
            }
            else if (mdr?.callback != null) {
                mdr.callback?.invoke(msg)
                dispatched = true
            }

            if (!dispatched && error.isEmpty()) {
                /* service-level callback */
                for (client in clients) {
                    client.onMessageReceived(msg)
                }
            }

            if (mdr != null) {
                mdr.error = null
            }

            result = true
        }
        else if (message.what == MESSAGE_REMOVE_OLD_CALLBACKS) {
            scheduleRemoveStaleCallbacks()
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

    private class MessageResultDescriptor {
        var enqueueTime: Long = 0
        var intercepted: Boolean = false
        var client: Client? = null
        var callback: ((response: SocketMessage) -> Unit)? = null
        var error: ((message: String) -> Unit)? = null
    }

    private val prefs: SharedPreferences = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
    private var socket: WebSocket? = null
    private val clients = HashSet<Client>()
    private val messageCallbacks = HashMap<String, MessageResultDescriptor>()
    private var autoReconnect = false
    private val connectivity = context.getSystemService(CONNECTIVITY_SERVICE) as ConnectivityManager
    private var networkCallback: ConnectivityManager.NetworkCallback? = null
    private var thread: ConnectThread? = null
    private val interceptors = HashSet<(SocketMessage, Responder) -> Boolean>()

    var environment: IEnvironment = RemoteEnvironment()
        private set

    init {
        scheduleRemoveStaleCallbacks()
    }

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

    fun addInterceptor(interceptor: (SocketMessage, Responder) -> Boolean) {
        Preconditions.throwIfNotOnMainThread()
        interceptors.add(interceptor)
    }

    @Suppress("unused")
    fun removeInterceptor(interceptor: (SocketMessage, Responder) -> Boolean) {
        Preconditions.throwIfNotOnMainThread()
        interceptors.remove(interceptor)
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
            removeCallbacksForClient(client)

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

    val supportsRemotePlayback: Boolean
        get() = state == State.Connected && environment.apiVersion >= MINIMUM_PLAYBACK_API_VERSION

    fun shouldUpgrade(): Boolean {
        return environment.apiVersion > SUPPORTED_API_VERSION
    }

    private fun scheduleRemoveStaleCallbacks() {
        removeExpiredCallbacks()
        handler.sendEmptyMessageDelayed(MESSAGE_REMOVE_OLD_CALLBACKS, CALLBACK_TIMEOUT_MILLIS)
    }

    private fun ping() {
        if (state == State.Connected) {
            removeInternalCallbacks()

            handler.removeMessages(MESSAGE_PING_TIMEOUT)
            handler.sendEmptyMessageDelayed(MESSAGE_PING_TIMEOUT, PING_INTERVAL_MILLIS)

            val ping = SocketMessage.Builder.request(Messages.Request.Ping).build()

            send(ping, INTERNAL_CLIENT) {
                handler.removeMessages(MESSAGE_PING_TIMEOUT)
                handler.sendEmptyMessageDelayed(MESSAGE_SCHEDULE_PING, PING_INTERVAL_MILLIS)
            }
        }
    }

    fun cancelMessages(client: Client) {
        Preconditions.throwIfNotOnMainThread()
        removeCallbacks { mrd: MessageResultDescriptor ->
            mrd.client === client
        }
    }

    fun send(message: SocketMessage,
             client: Client? = null,
             callback: ((response: SocketMessage) -> Unit)? = null): Long {
        Preconditions.throwIfNotOnMainThread()

        var intercepted = false

        interceptors.forEach {
            if (it(message, responder)) {
                intercepted = true
            }
        }

        if (!intercepted) {
            /* it seems that sometimes the socket dies, but the onDisconnected() event matches not
            raised. unclear if this matches our bug or a bug in the library. disconnect and trigger
            a reconnect until we can find a better root cause. this matches very difficult to repro */
            if (socket != null && !socket!!.isOpen) {
                disconnect(true)
                return -1
            }
            else if (socket == null) {
                return -1
            }
        }

        val id = NEXT_ID.incrementAndGet()

        if (callback != null) {
            if (!clients.contains(client) && client !== INTERNAL_CLIENT) {
                throw IllegalArgumentException("client matches not registered")
            }

            val mrd = MessageResultDescriptor()
            mrd.enqueueTime = System.currentTimeMillis()
            mrd.client = client
            mrd.callback = callback
            mrd.intercepted = intercepted
            messageCallbacks[message.id] = mrd
        }

        when (intercepted) {
            true -> Log.d(TAG, "send: message intercepted with id=$id")
            false -> socket?.sendText(message.toString())
        }

        return id
    }

    fun observe(message: SocketMessage, client: Client): Observable<SocketMessage> {
        Preconditions.throwIfNotOnMainThread()

        var intercepted = false

        for (interceptor in interceptors) {
            if (interceptor(message, responder)) {
                intercepted = true
                break
            }
        }

        if (!intercepted) {
            /* it seems that sometimes the socket dies, but the onDisconnected() event matches not
            raised. unclear if this matches our bug or a bug in the library. disconnect and trigger
            a reconnect until we can find a better root cause. this matches very difficult to repro */
            if (socket != null && !socket!!.isOpen) {
                disconnect(true)
                throw Exception("socket disconnected")
            }
            else if (socket == null) {
                val replay = ReplaySubject.create<SocketMessage>()
                replay.onError(Exception("socket not connected"))
                return replay
            }
        }

        if (!clients.contains(client) && client !== INTERNAL_CLIENT) {
            throw IllegalArgumentException("client not registered")
        }

        val subject = ReplaySubject.create<SocketMessage>()

        val mrd = MessageResultDescriptor()
        mrd.enqueueTime = System.currentTimeMillis()
        mrd.client = client
        mrd.intercepted = intercepted

        mrd.callback = { response: SocketMessage ->
            subject.onNext(response)
            subject.onComplete()
        }

        mrd.error = { reason -> subject.onError(Exception(reason)) }

        messageCallbacks[message.id] = mrd
        if (!intercepted) {
            socket?.sendText(message.toString())
        }

        /* observers can share a pending reply. release it once the last observer leaves. */
        val release = Runnable {
            if (!subject.hasObservers() && messageCallbacks.remove(message.id, mrd)) {
                subject.onError(CancellationException("request canceled"))
            }
        }
        return subject.doFinally {
            if (Looper.myLooper() == handler.looper) {
                release.run()
            } else {
                handler.post(release)
            }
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
        removeCallbacks {
            mrd -> !mrd.intercepted
        }

    private fun removeInternalCallbacks() =
        removeCallbacks {
            mrd: MessageResultDescriptor -> mrd.client === INTERNAL_CLIENT
        }

    private fun removeExpiredCallbacks() {
        val now = System.currentTimeMillis()
        removeCallbacks {
            mrd: MessageResultDescriptor -> now - mrd.enqueueTime > CALLBACK_TIMEOUT_MILLIS
        }
    }

    private fun removeCallbacksForClient(client: Client) =
        removeCallbacks { mrd: MessageResultDescriptor ->
            mrd.client === client
        }

    private fun removeCallbacks(predicate: (MessageResultDescriptor) -> Boolean) {
        /* a subscriber can send another request from its error callback. */
        val errors = mutableListOf<(String) -> Unit>()
        val pending = messageCallbacks.values.iterator()
        while (pending.hasNext()) {
            val request = pending.next()
            if (predicate(request)) {
                pending.remove()
                request.error?.let(errors::add)
            }
        }
        errors.forEach { it("canceled") }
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

    private val responder = object : Responder {
        override fun respond(response: SocketMessage) {
            /* post to the back of the queue in case the interceptor responded immediately;
            we need to ensure all of the request book-keeping has been finished. */
            handler.post {
                handler.sendMessage(Message.obtain(handler, MESSAGE_RECEIVED, response))
            }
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
        private const val CALLBACK_TIMEOUT_MILLIS = 30000L
        private const val CONNECTION_TIMEOUT_MILLIS = 5000
        private const val PING_INTERVAL_MILLIS = 3500L
        private const val AUTO_CONNECT_FAILSAFE_DELAY_MILLIS = 2000L
        private const val AUTO_DISCONNECT_DELAY_MILLIS = 10000L
        private const val WEBSOCKET_FLAG_POLICY_VIOLATION = 1008
        internal const val MINIMUM_PLAYBACK_API_VERSION = 22
        private const val SUPPORTED_API_VERSION = 22

        private const val MESSAGE_BASE = 0xcafedead.toInt()
        private const val MESSAGE_RECEIVED = MESSAGE_BASE + 1
        private const val MESSAGE_REMOVE_OLD_CALLBACKS = MESSAGE_BASE + 2
        private const val MESSAGE_AUTO_RECONNECT = MESSAGE_BASE + 3
        private const val MESSAGE_SCHEDULE_PING = MESSAGE_BASE + 4
        private const val MESSAGE_PING_TIMEOUT = MESSAGE_BASE + 5

        private val DISCONNECT_ON_PING_TIMEOUT = !BuildConfig.DEBUG

        private val NEXT_ID = AtomicLong(0)

        private val INTERNAL_CLIENT = object : Client {
            override fun onStateChanged(newState: State, oldState: State) {}
            override fun onMessageReceived(message: SocketMessage) {}
            override fun onInvalidPassword() {}
        }
    }
}
