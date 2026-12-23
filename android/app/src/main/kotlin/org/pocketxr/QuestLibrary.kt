// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.net.InetAddresses
import android.util.Base64
import com.tananaev.adblib.AdbBase64
import com.tananaev.adblib.AdbConnection
import com.tananaev.adblib.AdbCrypto
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.net.Inet4Address
import java.net.InetSocketAddress
import java.net.Socket
import java.security.MessageDigest
import java.util.concurrent.TimeUnit

internal class ImportError(val messageId: Int) : Exception()
internal data class QuestGame(val id: String, val version: Long)
internal data class QuestFile(val path: String, val bytes: Long, val storeId: String? = null, val asset:Boolean=false) {
    val name get() = path.substringAfterLast('/')
    val apk get() = name.endsWith(".apk")
}
internal data class QuestPlan(
    val game: QuestGame, val files: List<QuestFile>,
    val storeBuildId: String? = null, val omittedAssets: Int = 0, val assetsComplete: Boolean = true
) {
    val bytes get() = files.sumOf { it.bytes }
    val apkBytes get() = files.filter { it.apk }.sumOf { it.bytes }
    fun checkSpace(folder: File, saved:Long=0) {
        if (folder.usableSpace < bytes*2 - saved + (128L shl 20)) throw ImportError(R.string.quest_space)
    }
}

internal data class StoreListing(val games:List<QuestStoreGame>,val complete:Boolean)
internal data class QuestStoreGame(val id:String,val name:String,val packageName:String,val version:Long,val art:String="")

internal fun validAsset(name:String)=name.matches(Regex("[A-Za-z0-9][A-Za-z0-9_.-]{0,249}")) &&
    !name.endsWith(".apk",true) && !name.endsWith(".part",true) && !name.endsWith(".obb",true)

internal const val DIRECT_BUILD=1016070L
internal fun compatibility(pkg:String,version:Long) = when {
    pkg!=VRCHAT || version<=0 -> R.string.support_unknown
    version==DIRECT_BUILD -> R.string.support_known
    else -> R.string.support_missing
}
internal fun losesSupport(pkg:String,installed:Long?,next:Long)=
    pkg==VRCHAT && installed==DIRECT_BUILD && next>DIRECT_BUILD

internal interface StoreSource {
    fun account():String
    fun plan(owner:String,game:QuestStoreGame):QuestPlan
    fun download(owner:String,game:QuestStoreGame,plan:QuestPlan,file:QuestFile,folder:File,progress:(Long,Long)->Unit)
}

internal object QuestStore:StoreSource {
    override fun account():String {
        val status=org.json.JSONObject(PlatformAccount.status())
        if(status.has("error")) throw ImportError(R.string.account_error)
        return status.optString("library_key")
    }
    private fun error(code:String)=ImportError(when(code) {
        "incomplete" -> R.string.store_incomplete_library
        "library_format" -> R.string.store_library_format
        "library" -> R.string.store_library_failed
        "plan" -> R.string.store_plan_failed
        "plan_format" -> R.string.store_format_failed
        "no_build" -> R.string.store_no_build
        "account" -> R.string.account_error
        "response" -> R.string.store_response_failed
        "query" -> R.string.store_query_failed
        "unavailable" -> R.string.store_unavailable
        "transfer" -> R.string.store_transfer
        "throttled" -> R.string.store_throttled
        "login" -> R.string.store_login
        "ownership" -> R.string.store_ownership
        "network" -> R.string.store_network
        "changed" -> R.string.store_changed
        else -> R.string.quest_store_error
    })
    private fun result(value:String): org.json.JSONObject {
        val json=org.json.JSONObject(value)
        if(json.has("error")) throw error(json.getString("error"))
        return json
    }
    private inline fun <T> parse(message:Int,block:()->T):T = try {
        block()
    } catch(e:ImportError) { throw e }
      catch(_:org.json.JSONException) { throw ImportError(message) }
      catch(_:IllegalArgumentException) { throw ImportError(message) }
      catch(_:IllegalStateException) { throw ImportError(message) }

    fun games(owner:String) = parseListing(PlatformAccount.storeLibrary(owner))
    internal fun parseListing(data:String):StoreListing = parse(R.string.store_library_format) {
        val account=result(data)
        val rows=account.getJSONArray("games")
        check(rows.length()<=20000)
        var complete=account.optBoolean("complete",true)
        val games=(0 until rows.length()).mapNotNull { i ->
            val row=rows.optJSONObject(i)
            val id=row?.optString("id").orEmpty()
            if(row==null || !id.matches(Regex("[0-9]{5,24}"))) {
                complete=false
                return@mapNotNull null
            }
            fun field(key:String)=if(row.isNull(key)) "" else row.optString(key)
            val pkg=field("package")
            val name=field("name").take(120).ifBlank { pkg.ifBlank { id } }
            val version=field("version_code").toLongOrNull()?.coerceAtLeast(0) ?: 0L
            QuestStoreGame(id,name,pkg,version,field("art"))
        }.distinctBy { it.id }.sortedBy { if(it.packageName==VRCHAT) "" else it.name.lowercase() }
        if(!complete && games.isEmpty()) throw ImportError(R.string.store_incomplete_library)
        StoreListing(games,complete)
    }
    override fun plan(owner:String,game:QuestStoreGame) = parsePlan(game,PlatformAccount.storePlan(owner,game.id))
    internal fun parsePlan(game:QuestStoreGame,data:String):QuestPlan = parse(R.string.store_format_failed) {
        val json=result(data)
        val id=json.getString("app_id")
        val binary=json.getString("binary_id")
        val pkg=json.getString("package")
        val version=json.getString("version_code").toLong()
        check(id==game.id && binary.matches(Regex("[0-9]{5,24}")) &&
            (game.packageName.isEmpty() || pkg==game.packageName) && version>0 &&
            pkg.matches(Regex("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z][A-Za-z0-9_]*)+")) && pkg.length<=255)
        val rows=json.getJSONArray("files")
        check(rows.length() in 1..2048)
        val files=(0 until rows.length()).map { i ->
            val row=rows.getJSONObject(i)
            val fileId=row.getString("id")
            val name=row.getString("name")
            val kind=row.getString("kind")
            val size=row.getLong("size")
            check(fileId.matches(Regex("[0-9]{5,24}")) &&
                name.matches(Regex("[A-Za-z0-9][A-Za-z0-9_.-]{0,254}")) &&
                ((kind=="apk" && name=="$pkg.apk") || kind=="obb" || kind=="asset") && size in 1L..(1L shl 40))
            if(kind=="obb") check(name.matches(Regex("(main|patch)\\.[0-9]+\\.${Regex.escape(pkg)}\\.obb")))
            val asset=kind=="asset"
            if(asset) check(json.getBoolean("assets_complete") && (validAsset(name) ||
                name.matches(Regex("(main|patch)\\.[0-9]+\\.${Regex.escape(pkg)}\\.obb"))))
            QuestFile(name,size,fileId,asset && !name.endsWith(".obb"))
        }
        check(files.map { it.name.lowercase() }.distinct().size==files.size &&
            files.distinctBy { it.storeId }.size==files.size && files.count { it.apk }==1)
        QuestPlan(QuestGame(pkg,version),files,binary,json.optInt("unsupported_asset_files"),
            json.getBoolean("assets_complete"))
    }
    override fun download(owner:String,game:QuestStoreGame,plan:QuestPlan,file:QuestFile,folder:File,
                 progress:(Long,Long)->Unit) {
        check(plan.storeBuildId!=null && file.storeId!=null)
        val destination=File(folder,file.name)
        val failure=PlatformAccount.downloadStoreFile(owner,game.id,plan.storeBuildId,file.storeId,file.name,file.bytes,
            object:PlatformAccount.StoreProgress {
                override fun onProgress(done:Long,total:Long) { progress(done,total) }
            })
        if(failure!=null) throw error(failure)
        if(!destination.isFile || destination.length()!=file.bytes)
            throw ImportError(R.string.quest_transfer_error)
    }
}

// A fresh ADB identity belongs to this installation. Never use another app's keys.
internal object QuestBridge {
    @Synchronized private fun identity(context: Context): AdbCrypto {
        val encoder = AdbBase64 { Base64.encodeToString(it, Base64.NO_WRAP) }
        val secret = File(context.noBackupFilesDir, "quest-adb")
        val public = File(context.noBackupFilesDir, "quest-adb.pub")
        if (secret.isFile && public.isFile) return AdbCrypto.loadAdbKeyPair(encoder, secret, public)
        return AdbCrypto.generateAdbKeyPair(encoder).also { it.saveAdbKeyPair(secret, public) }
    }

    fun endpoint(text: String): InetSocketAddress {
        val address = InetAddresses.parseNumericAddress(text.substringBefore(':'))
        val port = text.substringAfter(':', "5555").toInt()
        require(address is Inet4Address && address.isSiteLocalAddress && port in 1..65535)
        return InetSocketAddress(address, port)
    }

    fun <T> read(context: Context, address: String, block: (QuestLibrary) -> T): T {
        val target = try { endpoint(address) } catch (_: IllegalArgumentException) {
            throw ImportError(R.string.quest_address_error)
        }
        return Socket().use { socket ->
            socket.connect(target, 5000)
            socket.soTimeout = 65000
            AdbConnection.create(socket,identity(context)).use { adb ->
                if (!adb.connect(60, TimeUnit.SECONDS, false)) throw ImportError(R.string.quest_connect_error)
                val source = QuestLibrary { command, consume ->
                    adb.open("exec:$command").use { stream ->
                        while (!stream.isClosed) {
                            val part = try { stream.read() } catch (e: IOException) {
                                if (stream.isClosed) break else throw e
                            }
                            consume(part)
                        }
                    }
                }
                block(source)
            }
        }
    }
}

/** Read-only commands for a single authorized headset. All variable names and paths are validated. */
internal class QuestLibrary(private val read: (String, (ByteArray) -> Unit) -> Unit) {
    private val packageName = Regex("[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)+")
    private val apkPath = Regex("/data/app/(?:[A-Za-z0-9_~+=.-]+/){1,2}(?:base|split_[A-Za-z0-9_.-]+)\\.apk")
    private fun text(command: String): String {
        val out = ByteArrayOutputStream()
        read("$command && echo __PXR_DONE__") { data ->
            check(out.size()+data.size <= 1024*1024)
            out.write(data)
        }
        val result = out.toString("UTF-8").trimEnd()
        check(result.endsWith("__PXR_DONE__"))
        return result.removeSuffix("__PXR_DONE__").trimEnd()
    }

    fun games(): List<QuestGame> {
        if (!text("getprop ro.product.model").contains("Quest",ignoreCase=true))
            throw ImportError(R.string.quest_wrong_device)
        val vr = text("cmd package query-activities --brief --components -a android.intent.action.MAIN -c com.oculus.intent.category.VR")
            .lineSequence().map { it.substringBefore('/') }.toSet()
        return text("pm list packages -3 --show-versioncode").lineSequence().mapNotNull { line ->
            val id = line.removePrefix("package:").substringBefore(' ')
            val version = line.substringAfter(" versionCode:", "").toLongOrNull() ?: return@mapNotNull null
            if (id !in vr || !packageName.matches(id) || id.length>255 || id.startsWith("org.pocketxr.") ||
                id=="org.pocketxr" || id.startsWith("org.meumeu.wivrn")) return@mapNotNull null
            QuestGame(id,version)
        }.distinctBy { it.id }.sortedBy { if (it.id==VRCHAT) "" else it.id.lowercase() }.toList()
    }

    fun plan(game: QuestGame): QuestPlan {
        if (game !in games()) throw ImportError(R.string.quest_changed)
        val id = game.id
        val paths = text("pm path $id").lines().map { it.removePrefix("package:") }
        check(paths.size in 1..128 && paths.all { apkPath.matches(it) && "/../" !in it && "/./" !in it })
        check(paths.count { it.endsWith("/base.apk") } == 1 && paths.map { it.substringBeforeLast('/') }.distinct().size==1)
        val folder = "/sdcard/Android/obb/$id"
        val obbs = text("if [ -d '$folder' ]; then ls -1 '$folder'; fi").lines().filter { it.endsWith(".obb") }
        val obbName = Regex("(?:main|patch)\\.[0-9]+\\.${Regex.escape(id)}\\.obb")
        if (obbs.size>16 || !obbs.all { obbName.matches(it) }) throw ImportError(R.string.quest_obb_format)
        val files = (paths + obbs.map { "$folder/$it" }).map { path ->
            val size = text("[ -f '$path' ] && [ ! -L '$path' ] && stat -c %s '$path'").toLong()
            check(size in 1L..(1L shl 40))
            QuestFile(path,size)
        }
        check(files.distinctBy { it.name }.size==files.size)
        return QuestPlan(game,files)
    }

    // Bound the old ADB client's input queue even on a slow phone filesystem.
    fun download(plan: QuestPlan, folder: File, progress: (Long) -> Unit) {
        if (plan != this.plan(plan.game)) throw ImportError(R.string.quest_changed)
        plan.checkSpace(folder)
        var total = 0L
        for (file in plan.files) {
            val hash = MessageDigest.getInstance("SHA-256")
            val target = File(folder,file.name)
            var bytes = 0L
            target.outputStream().buffered(131072).use { output ->
                while (bytes < file.bytes) {
                    val end = minOf(file.bytes,bytes+(8L shl 20))
                    read("dd if='${file.path}' bs=1048576 skip=${bytes shr 20} count=8 2>/dev/null") { data ->
                        bytes += data.size
                        if (bytes>end) throw ImportError(R.string.quest_transfer_error)
                        hash.update(data)
                        output.write(data)
                    }
                    if (bytes!=end) throw ImportError(R.string.quest_transfer_error)
                    progress(total+bytes)
                }
            }
            val expected = text("sha256sum '${file.path}'").substringBefore(' ')
            val actual = hash.digest().joinToString("") { "%02x".format(it) }
            if (actual != expected) throw ImportError(R.string.quest_transfer_error)
            total += bytes
        }
        if (plan != this.plan(plan.game)) throw ImportError(R.string.quest_changed)
    }
}
