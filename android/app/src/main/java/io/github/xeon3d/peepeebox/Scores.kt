package io.github.xeon3d.peepeebox

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.text.InputType
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Shared high scores.  A group's page (https://.../g/<code>, scores-server/) is both the
 * leaderboard and what the app talks to.  Before a game starts the image's scores go there
 * and everybody's come back; while it runs the two are exchanged every few seconds, and
 * leaving it sends the last ones.  Without a link nothing is ever sent.
 */
object Scores {
    private val LINK = Regex("^https://[A-Za-z0-9.-]+/g/[A-Z2-9]{16}")
    private const val MAX = 128 * 1024

    /** Seconds between two exchanges while a game is on. */
    const val EVERY = 15
    private val work = Executors.newSingleThreadExecutor()
    private val ui = Handler(Looper.getMainLooper())

    /** The image in the cabinet (CabinetActivity.select). */
    @Volatile var playing: String? = null

    private fun prefs(c: Context) = c.applicationContext.getSharedPreferences("scores", Context.MODE_PRIVATE)

    /**
     * What was set here (empty: sharing was turned off); before that, the link this copy of
     * the app was packed with, if any (assets/scores-link.txt).
     */
    fun link(c: Context): String? {
        val s = prefs(c).getString("link", null) ?: try {
            c.assets.open("scores-link.txt").use { it.readBytes().toString(Charsets.UTF_8) }
        } catch (e: java.io.IOException) {
            ""
        }
        return LINK.find(s.trim())?.value
    }

    private fun setLink(c: Context, link: String?) {
        if (link != link(c)) prefs(c).edit().remove("last").apply()
        prefs(c).edit().putString("link", link ?: "").apply()
        Native.nativeScoresPending("")
    }

    /**
     * done, on the UI thread and within [patience] ms whatever the network does: null, or why
     * it did not work.  The scores of the last time that did are used then.
     */
    fun sync(c: Context, image: String?, patience: Long = 7000, done: (String?) -> Unit = {}) {
        val link = link(c)
        if ((link == null) || (image == null)) return done(null)
        val answered = AtomicBoolean(false)
        fun answer(why: String?) {
            if (answered.compareAndSet(false, true)) done(why)
        }
        prefs(c).getString("last", null)?.let { Native.nativeScoresPending(it) }
        ui.postDelayed({ answer("The score server could not be reached.") }, patience)
        work.execute {
            var why: String? = null
            try {
                val text = exchange(link, Native.nativeScoresExport(image) ?: "")
                if (link == link(c)) {
                    prefs(c).edit().putString("last", text).apply()
                    Native.nativeScoresPending(text)
                }
            } catch (e: NoGroup) {
                why = "That group no longer exists."
            } catch (e: Exception) {
                why = "The score server could not be reached."
            }
            ui.post { answer(why) }
        }
    }

    private class NoGroup : Exception()

    private fun exchange(link: String, scores: String): String {
        val h = URL("$link/sync").openConnection() as HttpURLConnection
        try {
            h.requestMethod = "POST"
            h.connectTimeout = 4000
            h.readTimeout = 4000
            h.doOutput = true
            h.setRequestProperty("Content-Type", "text/plain")
            h.outputStream.use { it.write(scores.toByteArray(Charsets.US_ASCII)) }
            if (h.responseCode == 404) throw NoGroup()
            if (h.responseCode != 200) throw Exception("HTTP ${h.responseCode}")
            val out = StringBuilder()
            h.inputStream.reader(Charsets.UTF_8).use { r ->
                val buf = CharArray(8192)
                while (true) {
                    val n = r.read(buf)
                    if (n < 0) break
                    out.append(buf, 0, n)
                    if (out.length >= MAX) throw Exception("too long")
                }
            }
            return out.toString()
        } finally {
            h.disconnect()
        }
    }

    /** The group's link: paste it, look at the leaderboard, or stop sharing (empty). */
    fun show(a: Activity, image: String?) {
        val px = (24 * a.resources.displayMetrics.density).toInt()
        val field = EditText(a).apply {
            hint = "https://.../g/..."
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            isSingleLine = true
            setText(link(a) ?: "")
        }
        val body = LinearLayout(a).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(px, px / 3, px, 0)
            addView(TextView(a).apply {
                text = "Paste the link of your group's score page. Your scores and the names typed " +
                    "with them are sent there each time you play."
            })
            addView(field)
        }
        AlertDialog.Builder(a)
            .setTitle(R.string.scores)
            .setView(body)
            .setPositiveButton(R.string.save) { _, _ ->
                val s = field.text.toString().trim()
                val l = LINK.find(s)?.value
                if (l != null) {
                    setLink(a, l)
                    sync(a, image) { why ->
                        Toast.makeText(a, why ?: "Connected. Your scores are shared from now on.", Toast.LENGTH_LONG).show()
                    }
                } else if (s.isEmpty()) {
                    setLink(a, null)
                } else {
                    Toast.makeText(a, "That is not a score page link (https://.../g/ and 16 letters and digits).", Toast.LENGTH_LONG).show()
                }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .apply {
                link(a)?.let { l ->
                    setNeutralButton(R.string.leaderboard) { _, _ ->
                        try {
                            a.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(l)))
                        } catch (e: Exception) {
                            Toast.makeText(a, "No browser to open it with.", Toast.LENGTH_LONG).show()
                        }
                    }
                }
            }
            .show()
    }
}
