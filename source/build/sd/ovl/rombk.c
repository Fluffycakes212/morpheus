/* Tools > ROM backups (developer build):
 * back up one ROM (running or not) to the SD card, or restore a backup into the same ROM or into an empty ROM.
 * The storage engine does the work (backup.c); pg->names points it at the chosen ROM's partitions, the files keep the
 * normal names (boot_a.img ...), BACKUP.TXT records the ROM. Only the ROM's own set is offered (boot set + super +
 * metadata); userdata is not backed up here. Included by dev.c. */

static const u8 rb_part[9] = { 0, 2, 4, 6, 8, 10, 12, 17, 16 };   /* parts[] index of fm_base[0..8] */

struct rbn { char nm[9][40]; const char *names[NPART]; u64 size[NPART]; u32 avail; };

/* the partitions of ROM num as parts[] entries */
static int rb_names(struct gpt *g, u32 num, struct rbn *n)
{
	struct rom *r = rom_get(g, num);
	u32 b;
	memset(n, 0, sizeof(*n));
	if (!r)
		return -1;
	for (b = 0; b < 9; b++) {
		u64 by = 0;
		if (rom_part(g, r, b, n->nm[b], &by) < 0)
			continue;
		n->names[rb_part[b]] = n->nm[b];
		n->size[rb_part[b]] = part_size(n->nm[b]);
		if (n->size[rb_part[b]])
			n->avail |= 1u << rb_part[b];
	}
	return 0;
}

static void rb_backup(u8 *st, struct gpt *g, u32 num)
{
	struct pick *p = malloc(sizeof(*p));
	struct rbn *n = malloc(sizeof(*n));
	struct info in;
	char msg[96], rn[24];
	if (!p || !n)
		goto out;
	card_info(&in, msg, 1);
	sd_hw_off();
	if (in.err || !in.fat) {
		static const char *const l[] = { "Put a FAT32 or exFAT SD card in the phone." };
		ui_ask("No SD card", l, 1, 0, 0);
		goto out;
	}
	rb_names(g, num, n);
	rom_name(rn, num);
	memset(p, 0, sizeof(*p));
	memcpy(p->size, n->size, sizeof(p->size));
	p->avail = n->avail;
	p->mask = p->avail & ~(1u << SUPER);
	p->freeb = in.freeb > (4u << 20) ? in.freeb - (4u << 20) : 0;
	p->num = in.hi + 1;
	p->hide = 1;
	p->rom = rn;
	page("TOOLS  >  BACKUPS  >  BACK UP", "VOL: navigate   POWER: tick / select");
	if (pick_run(p))
		run_job_n(0, 0, p->mask, 0, n->names, num);
out:
	if (p)
		free(p);
	if (n)
		free(n);
}

/* restore: backup -> target ROM (its own or an empty one) -> ticks -> confirm */
static void rb_restore(u8 *st, struct gpt *g, u32 into)        /* into: only into this ROM (its page) */
{
	struct pick *p = malloc(sizeof(*p));
	struct bk *b = malloc(sizeof(*b) * NPART);
	struct rbn *n = malloc(sizeof(*n));
	struct bset *set;
	char ser[64], msg[96], t[64], a[16], rn[8][24], d[8][24];
	u32 i, k, cnt;
	int c;
	set = load_sets(&cnt);
	if (!p || !b || !n || !set)
		goto out;
	while ((c = set_pick("RESTORE", set, (int)cnt, 1)) >= 0) {
		struct ent e[ROM_MAX + 1];
		int ne = 0, id;
		if (sd_start(&i, msg) || backup_read(set[c].num, b, ser, msg)) {
			sd_hw_off();
			continue;
		}
		sd_hw_off();
		for (i = 0; i < g->nrom && ne < ROM_MAX; i++) {     /* the backup's own ROM, or an empty one */
			struct rom *r = &g->rom[i];
			if ((r->num != b[0].rom && r->state != R_EMPTY) || (into && r->num != into))
				continue;
			rom_name(rn[ne], r->num);
			snprintf(d[ne], sizeof(d[ne]), r->num == b[0].rom ? "its own ROM" : "empty ROM");
			e[ne] = (struct ent){ rn[ne], d[ne], 1, (int)r->num };
			ne++;
		}
		e[ne] = (struct ent){ "< Back", "Back to the backups.", 0, 0 };
		if (into && !ne) {
			static const char *const l[] = { "This backup is of another ROM,", "and this ROM is not empty." };
			ui_ask("Can't restore it here", l, 2, 0, 0);
			continue;
		}
		id = into ? (int)into : ui_pick("BACKUPS  >  RESTORE INTO", e, ne + 1, 0);
		if (!id)
			continue;
		rb_names(g, (u32)id, n);
		rom_name(rn[0], (u32)id);
		memset(p, 0, sizeof(*p));
		p->restore = 1;
		p->b = b;
		p->num = set[c].num;
		p->other = !streq(ser, phone_serial());
		p->hide = 1;
		p->rom = rn[0];
		for (i = 0; i < NPART; i++) {
			p->size[i] = b[i].size;
			if (b[i].present && (n->avail >> i & 1) && n->size[i] == b[i].size)
				p->avail |= 1u << i;
		}
		if (!p->avail) {
			static const char *const l[] = { "None of its partitions fits this ROM." };
			ui_ask("Nothing to restore", l, 1, 0, 0);
			continue;
		}
		page("BACKUPS  >  RESTORE", "VOL: navigate   POWER: tick / select");
		while (pick_run(p)) {
			const char *l[3];
			k = 0;
			size_txt(a, pick_bytes(p));
			snprintf(t, sizeof(t), "Overwrites %s of %s.", a, rn[0]);
			l[k++] = t;
			l[k++] = "Checked first; read back after.";
			if (confirm("Restore these partitions?", l, k)) {
				run_job_n(1, p->num, p->mask, b, n->names, (u32)id);
				goto out;
			}
			page("BACKUPS  >  RESTORE", "VOL: navigate   POWER: tick / select");
		}
	}
out:
	if (p)
		free(p);
	if (b)
		free(b);
	if (n)
		free(n);
	if (set)
		free(set);
}
