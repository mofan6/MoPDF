// An EPUB's first spine entry is often a title page, not the actual cover.
// Limit the inflated bytes even when a ZIP entry advertises a bogus size.
static fz_buffer* ReadEpubEntry(fz_context* ctx, fz_archive* zip, const char* path, size_t limit) {
    auto stream = fz_open_archive_entry(ctx, zip, path);
    fz_buffer* buf = nullptr;
    fz_var(buf);
    fz_try(ctx) {
        unsigned char block[8192];
        buf = fz_new_buffer(ctx, sizeof(block));
        while (size_t n = fz_read(ctx, stream, block, sizeof(block))) {
            if (n > limit) fz_throw(ctx, FZ_ERROR_LIMIT, "EPUB preview entry too large");
            fz_append_data(ctx, buf, block, n);
            limit -= n;
        }
    }
    fz_always(ctx) { fz_drop_stream(ctx, stream); }
    fz_catch(ctx) {
        fz_drop_buffer(ctx, buf);
        fz_rethrow(ctx);
    }
    return buf;
}

static const char* EpubCoverHref(fz_xml* package) {
    auto manifest = fz_xml_find_dfs(package, "manifest", nullptr, nullptr);
    for (auto item = fz_xml_find_down(manifest, "item"); item; item = fz_xml_find_next(item, "item")) {
        auto props = fz_xml_att(item, "properties");
        const char* space = " \t\r\n";
        while (props && *props) {
            props += strspn(props, space);
            size_t len = strcspn(props, space);
            if (len == 11 && !memcmp(props, "cover-image", len)) return fz_xml_att(item, "href");
            props += len;
        }
    }
    auto meta = fz_xml_find_dfs(package, "meta", "name", "cover");
    auto id = fz_xml_att(meta, "content");
    return id ? fz_xml_att(fz_xml_find_down_match(manifest, "item", "id", id), "href") : nullptr;
}

static void EpubEntryPath(fz_context* ctx, char (&path)[4096], const char* base, const char* href) {
    if (!href || !*href || strstr(href, "%00") || fz_snprintf(path, sizeof(path), "%s/%s", base, href) >= sizeof(path))
        fz_throw(ctx, FZ_ERROR_FORMAT, "Invalid EPUB resource name");
    auto relative = path + strlen(base) + 1;
    relative[strcspn(relative, "?#")] = 0;
    fz_urldecode(relative);
    if (!*relative || *relative == '/' || strpbrk(path, ":\\"))
        fz_throw(ctx, FZ_ERROR_FORMAT, "Non-local EPUB resource");
    fz_cleanname(path);
    if (!strncmp(path, "../", 3) || !strcmp(path, ".."))
        fz_throw(ctx, FZ_ERROR_FORMAT, "EPUB resource outside archive");
}

static fz_stream* OpenEpubCover(fz_context* ctx, fz_stream* source) {
    fz_archive* zip = nullptr;
    fz_xml *container = nullptr, *package = nullptr;
    fz_buffer* data = nullptr;
    fz_stream* result = nullptr;
    fz_var(zip);
    fz_var(container);
    fz_var(package);
    fz_var(data);
    fz_try(ctx) {
        zip = fz_open_zip_archive_with_stream(ctx, source);
        data = ReadEpubEntry(ctx, zip, "META-INF/container.xml", 64 << 10);
        container = fz_parse_xml(ctx, data, 0);
        fz_drop_buffer(ctx, data);
        data = nullptr;
        auto root = fz_xml_find_dfs(container, "rootfile", "full-path", nullptr);
        char path[4096], base[4096];
        EpubEntryPath(ctx, path, ".", fz_xml_att(root, "full-path"));
        fz_dirname(base, path, sizeof(base));
        data = ReadEpubEntry(ctx, zip, path, 2 << 20);
        package = fz_parse_xml(ctx, data, 0);
        fz_drop_buffer(ctx, data);
        data = nullptr;
        if (auto href = EpubCoverHref(package)) {
            EpubEntryPath(ctx, path, base, href);
            data = ReadEpubEntry(ctx, zip, path, 16 << 20);
            unsigned char* bytes = nullptr;
            if (fz_buffer_storage(ctx, data, &bytes) >= 8 && fz_recognize_image_format(ctx, bytes) != FZ_IMAGE_UNKNOWN)
                result = fz_open_buffer(ctx, data);
        }
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, data);
        fz_drop_xml(ctx, package);
        fz_drop_xml(ctx, container);
        fz_drop_archive(ctx, zip);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return nullptr;
    }
    return result;
}
