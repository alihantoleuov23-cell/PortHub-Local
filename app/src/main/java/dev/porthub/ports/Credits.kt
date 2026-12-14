package dev.porthub.ports

import android.content.Context
import kotlinx.serialization.Serializable

/** A donation or sponsorship link a port's developer publishes. */
@Serializable
data class DonateLink(val label: String, val url: String)

/** assets/credits.json entry for one GitHub repo. */
@Serializable
data class RepoCredits(
    val donate: List<DonateLink> = emptyList(),
    /** Set for PortHub's own forks: the original port, whose developer the credit goes to. */
    val forkOf: String? = null,
)

@Serializable
private data class CreditsFile(val version: Int, val repos: Map<String, RepoCredits>)

/** Who made a port and how to support them, as shown on its page. */
data class PortCredit(
    /** The original developer (GitHub owner). */
    val author: String,
    /** The original port's GitHub page. */
    val sourceUrl: String,
    /** True when PortHub installs its own build (a fork) of the original port. */
    val porthubBuild: Boolean,
    val donate: List<DonateLink>,
)

/**
 * Credits and donation links, from each port's FUNDING.yml and README (assets/credits.json).
 * Read from the bundled file only, so the links shown are the reviewed ones.
 */
class CreditsRepository(private val repos: Map<String, RepoCredits>) {
    constructor(context: Context) : this(context.assets.open("credits.json").use { parse(it.readBytes().decodeToString()) })

    companion object {
        fun parse(text: String): Map<String, RepoCredits> =
            PortJson.decodeFromString(CreditsFile.serializer(), text).repos.mapKeys { it.key.lowercase() }
    }

    /** The credit for the port installed from GitHub [repo] ("owner/name"). */
    fun forRepo(repo: String): PortCredit {
        val own = repos[repo.lowercase()]
        val original = own?.forkOf ?: repo
        val donate = (if (own?.forkOf != null) repos[original.lowercase()]?.donate else own?.donate).orEmpty()
            .filter { it.url.startsWith("https://") }
        return PortCredit(
            author = original.substringBefore('/'),
            sourceUrl = "https://github.com/$original",
            porthubBuild = own?.forkOf != null,
            donate = donate,
        )
    }
}
