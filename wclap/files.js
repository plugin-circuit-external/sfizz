// Files for sfizz's page, see files.h: the browser's dialogs, dropped files and folders, ZIP files, and messages about them.
// Goes in front of ui.js (--pre-js), so Module is the page's own.
{
    const most = 256 * 1024 * 1024 // files.h
    const sounds = /\.(wav|wave|flac|ogg|mp3|aif|aiff|aifc|wv|w64|caf)$/i
    const others = /\.(sfz|sfzh|inc|txt|h|def|xml|dspreset|scl|kbm|png|jpe?g|bmp|gif)$/i
    const mb = bytes => (bytes / 1048576).toFixed(bytes < 10485760 ? 1 : 0) + " MB"

    // The line at the bottom
    const box = document.createElement("div")
    box.id = "files"
    box.setAttribute("role", "status")
    box.hidden = true
    document.body.append(box)
    let hiding = 0
    const show = (text, stays) => {
        clearTimeout(hiding)
        box.textContent = text
        box.hidden = !text
        if (text && !stays) hiding = setTimeout(() => { box.hidden = true }, 5000 + 60 * text.length)
    }
    box.addEventListener("click", () => show(""))

    // A ZIP file as {path, size, file or stream}
    const readZip = async zip => {
        const view = async (start, end) => new DataView(await zip.slice(start, end).arrayBuffer())
        const tailStart = Math.max(0, zip.size - 65557), tail = await view(tailStart, zip.size)
        let at = tail.byteLength - 22
        while (at >= 0 && tail.getUint32(at, true) !== 0x06054b50) --at
        if (at < 0) throw new Error("This isn't a ZIP file.")
        const count = tail.getUint16(at + 10, true), size = tail.getUint32(at + 12, true), start = tail.getUint32(at + 16, true)
        if (count === 0xffff || size === 0xffffffff || start === 0xffffffff) throw new Error("This ZIP file is too large. Unpack it and open the folder.")
        const list = await view(start, start + size), files = []
        for (let n = 0, p = 0; n < count && p + 46 <= list.byteLength && list.getUint32(p, true) === 0x02014b50; ++n) {
            const flags = list.getUint16(p + 8, true), method = list.getUint16(p + 10, true)
            const packed = list.getUint32(p + 20, true), length = list.getUint32(p + 24, true), nameLength = list.getUint16(p + 28, true)
            const header = list.getUint32(p + 42, true), nameBytes = new Uint8Array(list.buffer, list.byteOffset + p + 46, nameLength)
            let path
            try { path = new TextDecoder("utf-8", {fatal: true}).decode(nameBytes) } catch { path = new TextDecoder("latin1").decode(nameBytes) }
            p += 46 + nameLength + list.getUint16(p + 30, true) + list.getUint16(p + 32, true)
            if (path.endsWith("/")) continue
            files.push({path: path.replaceAll("\\", "/"), size: length, open: async () => {
                if (flags & 1) throw new Error("This ZIP file has a password. Unpack it and open the folder.")
                if (method !== 0 && method !== 8) throw new Error("This ZIP file is packed in a way sfizz can't read. Unpack it and open the folder.")
                const local = await view(header, header + 30), data = header + 30 + local.getUint16(26, true) + local.getUint16(28, true)
                const part = zip.slice(data, data + packed)
                return method === 0 ? part : part.stream().pipeThrough(new DecompressionStream("deflate-raw"))
            }})
        }
        return files
    }

    /** Pieces of at most 1 MB. */
    const pieces = async function* (source) {
        const step = 1048576
        if (source instanceof Blob) {
            for (let at = 0; at < source.size; at += step) yield new Uint8Array(await source.slice(at, at + step).arrayBuffer())
            return
        }
        const reader = source.getReader()
        for (;;) {
            const {done, value} = await reader.read()
            if (done) return
            for (let at = 0; at < value.length; at += step) yield value.subarray(at, at + step)
        }
    }

    const withBytes = (bytes, f) => {
        const p = Module._malloc(bytes.length + 1)
        Module.HEAPU8.set(bytes, p)
        Module.HEAPU8[p + bytes.length] = 0
        try { f(p) } finally { Module._free(p) }
    }
    const text = new TextEncoder()

    let onWay = 0, wake = null, refused = false, busy = false
    Module.sfizzGot = () => { --onWay; wake && wake() }
    Module.sfizzSay = message => { refused = true; show(message) }

    /** files: [{path, size, open()}] */
    const send = async (files, scala) => {
        if (busy) return show("Another instrument is still loading.")
        busy = true
        try {
            const zips = files.filter(f => /\.zip$/i.test(f.path))
            if (zips.length > 0 && !files.some(f => /\.(sfz|dspreset)$/i.test(f.path))) files = (await Promise.all(zips.map(async f => readZip(await f.open())))).flat()
            files = files.filter(f => !/(^|\/)(\.|__MACOSX\/)/.test(f.path) && (sounds.test(f.path) || others.test(f.path)))
            files.sort((a, b) => a.path < b.path ? -1 : a.path > b.path ? 1 : 0)
            files = files.filter((f, i) => i === 0 || f.path !== files[i - 1].path)

            const depth = f => f.path.split("/").length
            const first = kind => files.filter(f => kind.test(f.path)).sort((a, b) => depth(a) - depth(b))[0]
            const open = scala ? first(/\.scl$/i) : first(/\.sfz$/i) || first(/\.dspreset$/i) || first(sounds)
            if (!open) return show(scala ? "There is no Scala file (.scl) in it." : "There is no SFZ file in it, and no sound sfizz can play.")
            if (scala) files = [open]
            const total = files.reduce((sum, f) => sum + f.size, 0)
            if (total > most) return show(`This is too large: it has ${mb(total)}, and an instrument can have ${mb(most)} here. Open a folder with only this instrument's files.`)

            refused = false
            onWay = 0
            Module._sfizz_files_begin(total)
            let sent = 0
            const part = (file, bytes) => {
                ++onWay
                withBytes(text.encode(file.path), path => withBytes(bytes, data => Module._sfizz_files_part(path, file.size, data, bytes.length)))
            }
            for (const file of files) {
                let size = 0
                for await (const bytes of pieces(await file.open())) {
                    size += bytes.length
                    if (size > file.size) break
                    part(file, bytes)
                    sent += bytes.length
                    if (!refused) show(`Loading ${mb(sent)} of ${mb(total)}…`, true)
                    while (onWay >= 8 && !refused) await new Promise(done => { wake = done })
                    if (refused) return
                }
                if (size !== file.size) throw new Error(`${file.path} is damaged.`)
                if (size === 0) part(file, new Uint8Array(0))
            }
            show("")
            withBytes(text.encode(open.path), path => Module._sfizz_files_end(scala, path))
        } catch (error) {
            show(error.message || String(error))
        } finally {
            busy = false
        }
    }
    const fromFile = (file, path) => ({path: path || file.webkitRelativePath || file.name, size: file.size, open: async () => file})

    // The dialogs. They stay in the document: some browsers drop the events of an input that isn't there
    const input = {}
    for (const [what, options] of Object.entries({folder: {webkitdirectory: true}, files: {multiple: true}, scala: {accept: ".scl"}})) {
        const element = input[what] = Object.assign(document.createElement("input"), {type: "file", hidden: true, id: "choose-" + what}, options)
        element.addEventListener("change", () => {
            const files = [...element.files].map(f => fromFile(f))
            element.value = ""
            if (files.length > 0) send(files, what === "scala")
        })
        document.body.append(element)
    }
    Module.sfizzChoose = what => input[what].click()

    // Dropped files and folders
    const walk = async (entry, files) => {
        if (entry.isFile) files.push(fromFile(await new Promise((done, fail) => entry.file(done, fail)), entry.fullPath.replace(/^\/+/, "")))
        else if (entry.isDirectory) {
            const reader = entry.createReader()
            for (;;) { // it gives at most 100 at once
                const entries = await new Promise((done, fail) => reader.readEntries(done, fail))
                if (entries.length === 0) break
                for (const e of entries) await walk(e, files)
            }
        }
    }
    window.addEventListener("dragover", e => {
        if (!e.dataTransfer || ![...e.dataTransfer.types].includes("Files")) return
        e.preventDefault()
        e.dataTransfer.dropEffect = "copy"
    })
    window.addEventListener("drop", async e => {
        if (!e.dataTransfer || ![...e.dataTransfer.types].includes("Files")) return
        e.preventDefault()
        const plain = [...e.dataTransfer.files], entries = [...e.dataTransfer.items].map(item => item.webkitGetAsEntry && item.webkitGetAsEntry()).filter(Boolean)
        try {
            const files = []
            if (entries.length > 0) for (const entry of entries) await walk(entry, files)
            else files.push(...plain.map(f => fromFile(f)))
            if (files.length > 0) send(files, files.length === 1 && /\.scl$/i.test(files[0].path))
        } catch (error) { show(error.message || String(error)) }
    })
}
