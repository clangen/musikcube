package io.casey.musikcube.remote.ui.browse.fragment

import androidx.lifecycle.Lifecycle
import io.casey.musikcube.remote.ui.shared.fragment.BaseFragment
import io.reactivex.disposables.Disposable

abstract class BrowsePageFragment : BaseFragment() {
    private var subscription: Disposable? = null
    internal val isLoadingEnabled get() = subscription != null

    internal fun enableLoading() {
        if (!isLoadingEnabled && viewLifecycleOwner.lifecycle.currentState.isAtLeast(Lifecycle.State.STARTED)) {
            subscription = observeLibrary()
        }
    }

    protected abstract fun observeLibrary(): Disposable
    protected open fun stopObservingLibrary() {}

    override fun onResume() {
        super.onResume()
        /* standalone detail screens have no pager to start their queries. */
        if (parentFragment !is BrowseFragment) {
            enableLoading()
        }
    }

    override fun onStop() {
        if (isLoadingEnabled) {
            subscription?.dispose()
            subscription = null
            stopObservingLibrary()
        }
        super.onStop()
    }
}
