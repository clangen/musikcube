package io.casey.musikcube.remote.ui.shared.fragment

import android.content.Context
import android.content.SharedPreferences
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.View
import android.animation.Animator
import android.animation.ObjectAnimator
import android.animation.ValueAnimator
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.widget.Toolbar
import androidx.fragment.app.Fragment
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.framework.IMixin
import io.casey.musikcube.remote.framework.MixinSet
import io.casey.musikcube.remote.framework.ViewModel
import io.casey.musikcube.remote.injection.DaggerViewComponent
import io.casey.musikcube.remote.injection.ViewComponent
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import io.casey.musikcube.remote.ui.shared.activity.IBackHandler
import io.casey.musikcube.remote.ui.shared.activity.IFilterable
import io.casey.musikcube.remote.ui.shared.activity.ITitleProvider
import io.casey.musikcube.remote.ui.shared.extension.collapseActionViewIfExpanded
import io.casey.musikcube.remote.ui.shared.extension.initToolbarIfNecessary
import io.casey.musikcube.remote.ui.shared.extension.setTitleFromIntent
import io.casey.musikcube.remote.ui.shared.mixin.ViewModelMixin
import io.reactivex.disposables.CompositeDisposable


open class BaseFragment: Fragment(), ViewModel.Provider, IBackHandler {
    private val mixins = MixinSet()
    protected val handler = Handler(Looper.getMainLooper())
    protected lateinit var prefs: SharedPreferences
    protected val component: ViewComponent =
        DaggerViewComponent.builder()
            .appComponent(Application.appComponent)
            .build()

    protected var paused = true
        private set

    protected var disposables = CompositeDisposable()
        private set

    protected open fun onInitObservables() {
        /* for subclass use */
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        mixins.onCreate(savedInstanceState ?: Bundle())
        prefs = Application.instance.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
        handler.post { onPostCreate(savedInstanceState) }
    }

    override fun onCreateAnimator(transit: Int, enter: Boolean, nextAnim: Int): Animator? {
        val container = activity?.findViewById<View>(id) ?: return null
        val width = container.width.toFloat()
        val height = container.height.toFloat()
        val page = view ?: return null
        /* fragment transactions keep a hiding page visible until its animator finishes. */
        val motion = when (nextAnim) {
            R.anim.slide_left -> ObjectAnimator.ofFloat(page, View.TRANSLATION_X, width, 0f)
            R.anim.slide_left_bg -> ObjectAnimator.ofFloat(page, View.TRANSLATION_X, 0f, -0.15f * width)
            R.anim.slide_right_bg -> ObjectAnimator.ofFloat(page, View.TRANSLATION_X, -0.15f * width, 0f)
            R.anim.slide_right -> ObjectAnimator.ofFloat(page, View.TRANSLATION_X, 0f, width)
            R.anim.slide_up -> ObjectAnimator.ofFloat(page, View.TRANSLATION_Y, height, 0f)
            R.anim.slide_down -> ObjectAnimator.ofFloat(page, View.TRANSLATION_Y, 0f, height)
            R.anim.stay_put_350 -> ValueAnimator.ofFloat(0f, 1f)
            else -> return super.onCreateAnimator(transit, enter, nextAnim)
        }
        motion.duration = if (nextAnim == R.anim.slide_up || nextAnim == R.anim.stay_put_350) 350L else 250L
        return motion
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        if (id == R.id.content_container && parentFragment == null) {
            view.setBackgroundResource(R.color.theme_background)
        }
        if (this is ITitleProvider) {
            toolbar?.setTitleFromIntent(title)
        }
        val enableFilter = (this is IFilterable) && this.addFilterToToolbar
        initToolbarIfNecessary(view, enableFilter)
    }

    open fun onPostCreate(savedInstanceState: Bundle?) {

    }

    override fun onStart() {
        super.onStart()
        mixins.onStart()
    }

    override fun onResume() {
        super.onResume()
        paused = false
        mixins.onResume()
        onInitObservables()
    }

    override fun onPause() {
        super.onPause()
        disposables.dispose()
        disposables = CompositeDisposable()
        paused = true
        mixins.onPause()
    }

    override fun onStop() {
        super.onStop()
        mixins.onStop()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        mixins.onSaveInstanceState(outState)
    }

    override fun onDestroy() {
        super.onDestroy()
        mixins.onDestroy()
    }

    override fun onInterceptBackButton(): Boolean =
        toolbar?.collapseActionViewIfExpanded() ?: false

    override fun <T: ViewModel<*>> createViewModel(): T? = null
    @Suppress("unused") protected fun <T: ViewModel<*>> getViewModel(): T = mixin(ViewModelMixin::class.java)?.get() as T
    protected fun <T: IMixin> mixin(mixin: T): T = mixins.add(mixin)
    protected fun <T: IMixin> mixin(cls: Class<out T>): T? = mixins.get(cls)

    val hasToolbar: Boolean
        get() = this.toolbar != null

    val toolbar: Toolbar?
        get() = this.view?.findViewById(R.id.toolbar)

    val extras: Bundle
        get() {
            if (arguments == null) {
                arguments = Bundle()
            }
            return requireArguments()
        }

    val appCompatActivity: AppCompatActivity
        get() = activity as AppCompatActivity

    val app: Application
        get() = Application.instance

}
