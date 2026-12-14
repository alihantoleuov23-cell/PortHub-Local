package dev.porthub.steam

import `in`.dragonbra.javasteam.steam.authentication.IAuthenticator
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import java.util.concurrent.CompletableFuture

/** What Steam Guard is currently asking the user for. */
sealed interface GuardPrompt {
    data class DeviceCode(val previousWrong: Boolean) : GuardPrompt
    data class EmailCode(val email: String?, val previousWrong: Boolean) : GuardPrompt
    /** Approve the sign-in in the Steam Mobile app. */
    data object DeviceConfirmation : GuardPrompt
}

/** Bridges JavaSteam's Steam Guard callbacks to the Compose UI. */
class UiAuthenticator : IAuthenticator {
    private val _prompt = MutableStateFlow<GuardPrompt?>(null)
    val prompt: StateFlow<GuardPrompt?> = _prompt

    @Volatile private var pendingCode: CompletableFuture<String>? = null

    override fun getDeviceCode(previousCodeWasIncorrect: Boolean): CompletableFuture<String> =
        ask(GuardPrompt.DeviceCode(previousCodeWasIncorrect))

    override fun getEmailCode(email: String?, previousCodeWasIncorrect: Boolean): CompletableFuture<String> =
        ask(GuardPrompt.EmailCode(email, previousCodeWasIncorrect))

    override fun acceptDeviceConfirmation(): CompletableFuture<Boolean> {
        // Returning true makes JavaSteam poll until the user approves in the Steam app.
        _prompt.value = GuardPrompt.DeviceConfirmation
        return CompletableFuture.completedFuture(true)
    }

    fun submitCode(code: String) {
        _prompt.value = null
        pendingCode?.complete(code.trim().uppercase())
        pendingCode = null
    }

    fun cancel() {
        _prompt.value = null
        pendingCode?.cancel(true)
        pendingCode = null
    }

    private fun ask(p: GuardPrompt): CompletableFuture<String> {
        val f = CompletableFuture<String>()
        pendingCode = f
        _prompt.value = p
        return f
    }
}
