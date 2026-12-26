/* Developer build: send a file to the SD card over USB (the card is not mounted by Android here, so a PC can't copy to it).
 * PC side: tools/morpheus_send.py. Commands (all after `fastboot stage <data>`, the data is in lk's download buffer):
 *   oem morpheus put begin      staged: "MPUT1\0\0\0", u64 size, 32 B SHA-256 of the whole file, name (NUL ended)
 *                               -> card on, MORPHEUS/UPDATES made if missing, room checked, "<name>.part" made with all its clusters
 *   oem morpheus put <offset>   staged: the next piece (whole MB, any size for the last one); written, read back, added to the hash
 *   oem morpheus put end        size and SHA-256 checked, "<name>.part" becomes "<name>" (an older file of that name is replaced only now)
 *   oem morpheus put cancel     the .part file is deleted
 * A transfer that stops leaves "<name>.part" (unfinished: never listed as a zip / .bin). Included by dev.c. */

#define PUT_MAGIC 0x3154555048524f4dULL        /* "MORPHUT1" */
#define PUT_CH (1u << 20)
struct sput {
	u64 magic;
	struct vol v;
	u8 *sec, *cmp, *last;
	clus_t dir, first;
	struct fcur fc;
	u64 size, done;
	struct sha256 h;
	u8 want[32];
	char name[48], part[56], n83[12];
	u32 t0;
};

static struct sput *put_get(void)
{
	struct fbram *r = fb_ram();
	struct sput *s = r ? (struct sput *)r->put : 0;
	return s && s->magic == PUT_MAGIC ? s : 0;
}

static void put_close(struct sput *s, int del)
{
	struct fbram *r = fb_ram();
	if (!s)
		return;
	if (s->v.dev) {
		if (del) {                      /* drop the unfinished file */
			struct fent *f = malloc(sizeof(*f) * FM_MAX);
			u32 n = f ? dir_list(&s->v, s->dir, f, FM_MAX) : 0, i;
			for (i = 0; i < n; i++)
				if (streq(f[i].name, s->part)) {
					struct dent d = { f[i].clus, f[i].size, f[i].dc, f[i].idx, f[i].attr };
					if (!dir_del(&s->v, &d) && d.clus)
						fat_free_chain(&s->v, d.clus);
				}
			if (f)
				free(f);
		}
		fat_flush(&s->v);
		vol_close(&s->v);
	}
	sd_hw_off();
	s->magic = 0;
	if (s->sec) free(s->sec);
	if (s->cmp) free(s->cmp);
	if (s->last) free(s->last);
	free(s);
	if (r) {
		r->put = 0;
		r->put_total = 0;
	}
}

/* a file of this long name in dir: deleted (and its clusters freed). 0 = none or gone */
static int put_drop(struct vol *v, clus_t dir, const char *name)
{
	struct fent *f = malloc(sizeof(*f) * FM_MAX);
	u32 n, i;
	int e = 0;
	if (!f)
		return -1;
	n = dir_list(v, dir, f, FM_MAX);
	for (i = 0; i < n && !e; i++)
		if (!(f[i].attr & 0x10) && streq(f[i].name, name)) {
			struct dent d = { f[i].clus, f[i].size, f[i].dc, f[i].idx, f[i].attr };
			e = dir_del(v, &d) || (d.clus && fat_free_chain(v, d.clus));
		}
	free(f);
	return e;
}

static int put_begin(char *msg)
{
	const u8 *b = (const u8 *)LKG64(DL_BASE);
	u32 n = LKG(DL_SIZE), mb, i, clb, c;
	struct sput *s;
	struct fbram *r = fb_ram();
	clus_t m;
	struct dent d;
	u64 need;
	if (!r || !b || n < 48 || neq(b, "MPUT1\0\0\0", 8)) {
		snprintf(msg, 96, "stage the header first (tools/morpheus_send.py)");
		return 1;
	}
	put_close(put_get(), 1);
	s = malloc(sizeof(*s));
	if (!s) {
		snprintf(msg, 96, "out of memory");
		return 1;
	}
	memset(s, 0, sizeof(*s));
	memcpy(&s->size, b + 8, 8);
	memcpy(s->want, b + 16, 32);
	for (i = 0; i < n - 48 && i < sizeof(s->name) - 1 && b[48 + i]; i++)
		s->name[i] = b[48 + i];
	s->name[i] = 0;
	for (i = 0; s->name[i]; i++)
		if (s->name[i] == '/' || s->name[i] == '\\' || s->name[i] < ' ' || s->name[i] == ':' || s->name[i] == '*' || s->name[i] == '?' ||
		    s->name[i] == '"' || s->name[i] == '<' || s->name[i] == '>' || s->name[i] == '|')
			break;
	if (!s->name[0] || s->name[i] || slen(s->name) > 42 || s->name[0] == '.') {
		free(s);
		snprintf(msg, 96, "bad file name (42 letters at most, no / : * ? \" < > |)");
		return 1;
	}
	snprintf(s->part, sizeof(s->part), "%s.part", s->name);
	s->sec = malloc(4096);
	s->cmp = malloc(PUT_CH);
	s->last = malloc(512);
	s->magic = PUT_MAGIC;
	r->put = s;
	if (!s->sec || !s->cmp || !s->last) {
		put_close(s, 0);
		snprintf(msg, 96, "out of memory");
		return 1;
	}
	if (!sd_present()) {
		put_close(s, 0);
		snprintf(msg, 96, "no SD card in the phone");
		return 1;
	}
	if (sd_start(&mb, msg)) {
		put_close(s, 0);
		return 1;
	}
	if (vol_open(&s->v, s->sec)) {
		s->v.dev = 0;
		put_close(s, 0);
		snprintf(msg, 96, "the card is not FAT32 or exFAT");
		return 1;
	}
	if (!s->v.f.ex && s->size > 0xffffffffULL) {
		put_close(s, 0);
		snprintf(msg, 96, "over 4 GB: FAT32 can't hold it, use an exFAT card");
		return 1;
	}
	if (dir_morpheus(&s->v, &m, 1) || (dir_find(&s->v, m, "UPDATES    ", &d) ? dir_mkdir(&s->v, m, "UPDATES    ", "UPDATES", &s->dir) :
	    ((s->dir = d.clus), !(d.attr & 0x10)))) {
		put_close(s, 0);
		snprintf(msg, 96, "MORPHEUS/UPDATES can't be made");
		return 1;
	}
	if (put_drop(&s->v, s->dir, s->part)) {          /* an earlier transfer that stopped */
		put_close(s, 0);
		snprintf(msg, 96, "card write failed");
		return 1;
	}
	clb = s->v.f.spc * 512;
	need = (s->size + clb - 1) / clb;
	fat_flush(&s->v);
	c = fat_count(&s->v.f, s->v.dev, s->cmp, PUT_CH);
	if (c == 0xffffffffu || need + 1 > c) {
		put_close(s, 0);
		snprintf(msg, 96, "not enough room on the card");
		return 1;
	}
	for (i = 1; i < 1000000; i++) {                 /* a free short name */
		snprintf(s->n83, sizeof(s->n83), "MS%06u   ", i);
		{
			u32 k = slen(s->name), e = k;
			while (e && s->name[e - 1] != '.')
				e--;
			if (e) {                        /* the extension, upper case */
				u32 j;
				for (j = 0; j < 3 && s->name[e + j]; j++) {
					char ch = s->name[e + j];
					s->n83[8 + j] = ch >= 'a' && ch <= 'z' ? ch - 32 : (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ? ch : '_';
				}
			}
		}
		if (dir_find(&s->v, s->dir, s->n83, &d))
			break;
	}
	if ((need && fat_alloc(&s->v, (u32)need, &s->first)) || dir_add(&s->v, s->dir, s->n83, s->part, need ? s->first : 0, s->size, 0x20) ||
	    fat_flush(&s->v)) {
		put_close(s, 0);
		snprintf(msg, 96, "the card is full");
		return 1;
	}
	fc_start(&s->v, &s->fc, s->first);
	sha256_init(&s->h);
	s->t0 = cur_ms();
	r->put_total = s->size;
	r->put_done = 0;
	snprintf(r->put_name, sizeof(r->put_name), "%s", s->name);
	snprintf(msg, 96, "%s.part made", s->name);
	fastboot_info(msg);
	return 0;
}

static int put_piece(const char *arg, char *msg)
{
	struct sput *s = put_get();
	struct fbram *r = fb_ram();
	const u8 *b = (const u8 *)LKG64(DL_BASE);
	u32 n = LKG(DL_SIZE), k = 0, lba, i, step = 0;
	u64 at = 0;
	const char *p = arg;
	if (!s) {
		snprintf(msg, 96, "no transfer: put begin first");
		return 1;
	}
	if (p[0] == '0' && p[1] == 'x')
		p += 2;
	for (; *p; p++)
		at = at << 4 | (*p >= 'a' ? *p - 'a' + 10 : *p >= 'A' ? *p - 'A' + 10 : *p - '0');
	if (at != s->done) {
		snprintf(msg, 96, "out of order: card has %llu, got %llu", (unsigned long long)s->done, (unsigned long long)at);
		return 1;
	}
	if (!b || !n || s->done + n > s->size || (s->done + n < s->size && n % PUT_CH)) {
		snprintf(msg, 96, "bad piece: %u bytes", n);
		return 1;
	}
	while (k < n) {
		i = fc_next(&s->fc, PUT_CH, &lba);
		if (!i)
			break;
		if (n - k >= i) {               /* whole run */
			if (v_wr(&s->v, lba, b + k, i / 512) || v_rd(&s->v, lba, s->cmp, i / 512) || neq(s->cmp, b + k, i))
				break;
		} else {                        /* the file's end: whole sectors, then the last one through a buffer */
			u32 full = (n - k) & ~511u;
			if (full && (v_wr(&s->v, lba, b + k, full / 512) || v_rd(&s->v, lba, s->cmp, full / 512) || neq(s->cmp, b + k, full)))
				break;
			if (n - k > full) {
				memset(s->last, 0, 512);
				memcpy(s->last, b + k + full, n - k - full);
				if (v_wr(&s->v, lba + full / 512, s->last, 1) || v_rd(&s->v, lba + full / 512, s->cmp, 1) ||
				    neq(s->cmp, s->last, 512))
					break;
			}
			i = n - k;
		}
		sha256_update(&s->h, b + k, i);
		k += i;
		wdt_kick();
		if ((k >> 24) != step) {        /* every 16 MB: the PC sees it is alive */
			step = k >> 24;
			snprintf(msg, 96, "%u MB", (u32)((s->done + k) >> 20));
			fastboot_info(msg);
		}
	}
	if (k < n) {
		snprintf(msg, 96, "card write or read back failed at %llu", (unsigned long long)(s->done + k));
		put_close(s, 0);                /* .part stays: unfinished */
		return 1;
	}
	s->done += n;
	if (r)
		r->put_done = s->done;
	snprintf(msg, 96, "%llu of %llu bytes, read back", (unsigned long long)s->done, (unsigned long long)s->size);
	fastboot_info(msg);
	return 0;
}

static int put_end(char *msg)
{
	struct sput *s = put_get();
	u8 h[32];
	struct fent *f;
	u32 n, i, secs;
	int e = 1;
	if (!s) {
		snprintf(msg, 96, "no transfer: put begin first");
		return 1;
	}
	if (s->done != s->size) {
		snprintf(msg, 96, "only %llu of %llu bytes sent", (unsigned long long)s->done, (unsigned long long)s->size);
		return 1;
	}
	sha256_final(&s->h, h);
	if (neq(h, s->want, 32)) {
		snprintf(msg, 96, "SHA-256 differs: file deleted, send it again");
		put_close(s, 1);
		return 1;
	}
	f = malloc(sizeof(*f) * FM_MAX);
	if (f && !put_drop(&s->v, s->dir, s->name)) {   /* an older file of that name goes only now */
		n = dir_list(&s->v, s->dir, f, FM_MAX);
		for (i = 0; i < n; i++)
			if (streq(f[i].name, s->part)) {
				struct dent d = { f[i].clus, f[i].size, f[i].dc, f[i].idx, f[i].attr };
				e = dir_del(&s->v, &d) || dir_add(&s->v, s->dir, s->n83, s->name, d.clus, d.size, 0x20) || fat_flush(&s->v);
				break;
			}
	}
	if (f)
		free(f);
	if (e) {
		snprintf(msg, 96, "rename failed: the .part file is kept");
		put_close(s, 0);
		return 1;
	}
	secs = (cur_ms() - s->t0) / 1000;
	snprintf(msg, 96, "SHA-256 right, %u s: in MORPHEUS/UPDATES", secs);
	fastboot_info(msg);
	put_close(s, 0);
	return 0;
}

/* oem morpheus put ...: 0 OKAY, 1 FAIL msg, -1 not a put command */
static int put_fb(const char *arg, char *msg)
{
	if (neq(arg, "put", 3) || (arg[3] && arg[3] != ' '))
		return -1;
	arg += arg[3] ? 4 : 3;
	if (streq(arg, "begin"))
		return put_begin(msg);
	if (streq(arg, "end"))
		return put_end(msg);
	if (streq(arg, "cancel")) {
		struct sput *s = put_get();
		put_close(s, 1);
		snprintf(msg, 96, s ? "stopped, unfinished file deleted" : "nothing to stop");
		fastboot_info(msg);
		return 0;
	}
	if (*arg >= '0' && *arg <= '9')
		return put_piece(arg, msg);
	snprintf(msg, 96, "oem morpheus put begin|<offset>|end|cancel");
	return 1;
}
