;=======================================================================
; HBFS repair - the recovery console's half of the storage contract
;
; tools/fsck_hbfs.py checks a volume offline; this does the same walk against a
; mounted volume, from the shell, so a machine that will not come up usable can
; still be told what is wrong with its disk - and fix what is safe to fix.
;
; Checked, in the classes the offline checker reports:
;   * a block referenced by an entry but not marked allocated - the data is
;     there, the bitmap forgot it, and the next allocation hands the block to
;     someone else;
;   * a block marked allocated that nothing references - a leak;
;   * a block two entries both claim - reported, never "fixed": freeing it
;     truncates one of them and no rule here can say which one deserves it;
;   * an entry with an empty name, a '/' in the name, an unknown type, a block
;     range outside the data area, or an xattr pointer outside it.
;
; The walk borrows the resident bitmap as its own scratch: referenced bits are
; cleared as they are met, so what is still set afterwards is exactly the
; leaks, and a second pass sets the referenced bits again. Nothing is written
; until the end, so a machine that dies mid-check leaves the volume untouched,
; and a journalled repair that dies while writing metadata can be rolled back.
;=======================================================================

REPAIR_MAX_DEPTH      equ HBFS_DT_MAX_DEPTH

repair_ref_total:     dd 0      ; blocks the tree claims, duplicates included
repair_missing:       dd 0      ; claimed, but the bitmap said free
repair_claim_missing: dd 0      ; blocks the last repair_claim found free
repair_bad:           dd 0      ; entries that cannot be trusted
repair_shared:        dd 0      ; blocks claimed twice
repair_entries:       dd 0      ; live entries seen
repair_orphans:       dd 0      ; set in the bitmap, claimed by nothing
repair_alloc_before:  dd 0
repair_count_bad:     dd 0      ; the superblock's free count disagrees with the bitmap
repair_expected:      dd 0      ; blocks that should be set after the repair
repair_mode:          dd 0      ; 0 = clear as we go, 1 = set (rebuild)
repair_fix_wanted:    dd 0      ; 1 = the operator asked for a repair

;-----------------------------------------------------------------------
; repair_claim - claim [start, start+count) in the resident bitmap
;   In : EAX = start (data-area block), ECX = count
;   Mode 0: clear each bit, counting claims and the blocks it found free.
;   Mode 1: set each bit. Neither mode writes anything.
;-----------------------------------------------------------------------
repair_claim:
        pushad
        mov dword [repair_claim_missing], 0
        test ecx, ecx
        jle .rc_done
.rc_loop:
        test ecx, ecx
        jle .rc_done
        cmp eax, [hbfs_total_blocks]
        jae .rc_out_of_range
        mov edx, eax
        shr edx, 3
        mov esi, eax
        and esi, 7
        cmp dword [repair_mode], 0
        jne .rc_set_bit
        inc dword [repair_ref_total]
        btr dword [hbfs_bitmap_buf + edx], esi
        jc .rc_advance
        inc dword [repair_missing]
        inc dword [repair_claim_missing]
        jmp .rc_advance
.rc_set_bit:
        ; The rebuild pass sets one bit per claim, so a claim that finds its
        ; bit already set is a second entry naming the same block - whatever
        ; the disk's bitmap happened to say about it.
        bts dword [hbfs_bitmap_buf + edx], esi
        jnc .rc_advance
        inc dword [repair_shared]
        jmp .rc_advance
.rc_advance:
        inc eax
        dec ecx
        jmp .rc_loop
.rc_out_of_range:
        inc dword [repair_bad]
.rc_done:
        popad
        ret

;-----------------------------------------------------------------------
; repair_claim_extent - claim a v4 extent entry's block and its data runs
;   In : EDI = directory entry, HBFS4_DE_EXTENTS set
;   Out: CF = 1 when the extent block cannot be trusted
;
; The extent block is a metadata run like any other, so its trailing CRC-32C is
; checked before a run in it is believed. A run that leaves the volume, or a
; zero count, is damage: claiming it would free a live block or claim someone
; else's, and neither is a repair.
;-----------------------------------------------------------------------
repair_claim_extent:
        push ebx
        push ecx
        push edx
        push esi
        push edi

        mov eax, [edi + HBFS_DE_BLKCNT]
        mov [.rce_expected], eax
        mov eax, [edi + HBFS_DE_SIZE]
        ; ceil(size / 4096) without overflowing at 4 GiB.
        mov edx, eax
        shr eax, 12
        and edx, HBFS_BLOCK_SIZE - 1
        jz .rce_size_ok
        inc eax
.rce_size_ok:
        cmp eax, [.rce_expected]
        ja .rce_bad
        mov dword [.rce_total], 0
        mov ebx, [edi + HBFS_DE_BLOCK]          ; extent block number
        cmp ebx, [hbfs_total_blocks]
        jae .rce_bad
        mov eax, ebx
        imul eax, HBFS_SECTORS_PER_BLK
        add eax, HBFS_DATA_START
        mov ecx, HBFS_SECTORS_PER_BLK
        mov edi, hbfs_extent_buf
        call blk_cache_read
        jc .rce_bad
        ; hbfs_verify_run uses EBX for the trailer pointer and does not
        ; preserve it: keeping the extent block number there turned the claim
        ; that follows into a claim on a kernel address.
        push ebx
        mov eax, hbfs_extent_buf
        mov ecx, HBFS_BLOCK_SIZE
        call hbfs_verify_run
        pop ebx
        jc .rce_bad
        cmp dword [hbfs_extent_buf], HBFS4_EXTENT_MAGIC
        jne .rce_bad
        mov eax, [hbfs_extent_buf + 4]          ; number of runs
        test eax, eax
        jz .rce_bad
        cmp eax, HBFS4_EXTENT_MAX
        ja .rce_bad
        mov [.rce_left], eax

        ; The extent block itself is one allocated block.
        mov eax, ebx
        mov ecx, 1
        call repair_claim

        lea esi, [hbfs_extent_buf + HBFS4_EXTENT_HDR]
.rce_run:
        mov eax, [esi]
        mov edx, [esi + 4]
        test edx, edx
        jz .rce_bad
        add [.rce_total], edx
        jc .rce_bad
        cmp eax, [hbfs_total_blocks]
        jae .rce_bad
        add eax, edx
        jc .rce_bad
        cmp eax, [hbfs_total_blocks]
        ja .rce_bad
        mov eax, [esi]
        mov ecx, [esi + 4]
        call repair_claim
        add esi, HBFS4_EXTENT_RECORD
        dec dword [.rce_left]
        jnz .rce_run
        mov eax, [.rce_total]
        cmp eax, [.rce_expected]
        jne .rce_bad

        pop edi
        pop esi
        pop edx
        pop ecx
        pop ebx
        clc
        ret
.rce_bad:
        pop edi
        pop esi
        pop edx
        pop ecx
        pop ebx
        stc
        ret
.rce_left: dd 0
.rce_expected: dd 0
.rce_total: dd 0

;-----------------------------------------------------------------------
; repair_entry - check one entry, claim what it owns, name a child to walk
;   In : EDI = entry pointer (inside hbfs_dir_buf)
;   Out: EAX = start LBA of a subdirectory, or 0
;        ECX = its sector count
;-----------------------------------------------------------------------
repair_entry:
        push ebx
        push edx
        push esi
        push edi
        mov dword [.re_child_lba], 0
        mov dword [.re_child_sects], 0
        mov dword [.re_dir_untrusted], 0
        cmp dword [repair_mode], 0
        jne .re_counted
        inc dword [repair_entries]
.re_counted:

        ; A path is not a name, and a name is not empty
        cmp byte [edi + HBFS_DE_NAME], 0
        je .re_bad
        xor ecx, ecx
.re_name:
        mov al, [edi + ecx]
        test al, al
        jz .re_name_ok
        cmp al, '/'
        je .re_bad
        inc ecx
        cmp ecx, HBFS_MAX_FILENAME
        jbe .re_name                    ; the terminator may sit in the last byte
        jmp .re_bad                       ; no terminator within the field
.re_name_ok:

        movzx eax, byte [edi + HBFS_DE_TYPE]
        cmp eax, FTYPE_TEXT
        jb .re_bad_type
        cmp eax, FTYPE_STREAM
        ja .re_bad_type
        mov [.re_type], eax

        ; A v4 extent entry does not own one contiguous range: `start` names
        ; the extent block and the data lives in the runs that block lists.
        ; Claiming [start, blocks) there would claim somebody else's blocks and
        ; leave the real runs to be freed as leaks, which is data loss.
        cmp dword [hbfs_super_buf], HBFS4_MAGIC
        jne .re_contiguous
        test word [edi + HBFS_DE_FLAGS], HBFS4_DE_EXTENTS
        jz .re_contiguous
        call repair_claim_extent
        jc .re_bad
        jmp .re_no_blocks
.re_contiguous:

        ; The entry's data blocks
        mov eax, [edi + HBFS_DE_BLOCK]
        mov ecx, [edi + HBFS_DE_BLKCNT]
        test ecx, ecx
        jle .re_no_blocks
        mov edx, eax
        add edx, ecx
        cmp edx, [hbfs_total_blocks]
        ja .re_bad
        call repair_claim

        ; A directory whose own allocation is not marked used may already
        ; have been handed to another file: its bytes cannot be trusted as a
        ; directory, so report it damaged and do not descend into it. The
        ; rebuild pass starts from a zeroed bitmap, so this check is only
        ; meaningful for the first pass.
        cmp dword [repair_mode], 0
        jne .re_no_blocks
        cmp dword [.re_type], FTYPE_DIR
        jne .re_no_blocks
        cmp dword [repair_claim_missing], 0
        je .re_no_blocks
        inc dword [repair_bad]
        mov dword [.re_dir_untrusted], 1
.re_no_blocks:

        ; The xattr block is a block too
        cmp dword [edi + HBFS_DE_XATTR_LBA], 0
        je .re_no_xattr
        cmp word [edi + HBFS_DE_XATTR_COUNT], HBFS_XATTR_PER_BLOCK
        ja .re_bad_xattr
        mov eax, [edi + HBFS_DE_XATTR_LBA]
        sub eax, HBFS_DATA_START
        jb .re_bad
        mov ecx, HBFS_SECTORS_PER_BLK
        xor edx, edx
        div ecx                            ; EAX = data block, EDX = sector offset
        test edx, edx
        jnz .re_bad                        ; a run starts on a block boundary
        mov ecx, 1
        call repair_claim
.re_no_xattr:

        ; A subdirectory is walked, not merely claimed
        cmp dword [.re_type], FTYPE_DIR
        jne .re_out
        cmp dword [.re_dir_untrusted], 0
        jne .re_out
        mov ecx, [edi + HBFS_DE_BLKCNT]
        test ecx, ecx
        jz .re_out
        ; A directory that claims more blocks than the directory buffer holds
        ; cannot be walked: reading it would overrun the buffer and hand the
        ; rest of the kernel whatever followed. Believe the tree's shape only
        ; up to what a directory can be.
        cmp ecx, HBFS_ROOT_DIR_BLOCKS
        ja .re_bad
        mov eax, [edi + HBFS_DE_BLOCK]
        shl ecx, 3                         ; blocks -> sectors
        imul eax, eax, HBFS_SECTORS_PER_BLK
        add eax, HBFS_DATA_START           ; block -> LBA
        mov [.re_child_lba], eax
        mov [.re_child_sects], ecx
        jmp .re_out
.re_bad_type:
        jmp .re_bad
.re_bad_xattr:
.re_bad:
        inc dword [repair_bad]
.re_out:
        pop edi
        pop esi
        pop edx
        pop ebx
        mov eax, [.re_child_lba]
        mov ecx, [.re_child_sects]
        ret

.re_type:          dd 0
.re_child_lba:     dd 0
.re_child_sects:   dd 0
.re_dir_untrusted: dd 0

;-----------------------------------------------------------------------
; repair_walk - walk one directory and everything under it
;   In : EBX = directory start LBA, ECX = sectors, EDX = depth
;
; Every value this frame needs lives on its own stack frame - the directory's
; LBA, its sector count, the depth, the slot count and the slot index - because
; the recursion reuses every register it touches. Keeping any of it in a static
; is what made the first version walk the first subdirectory and stop: the
; child overwrote the parent's index and the loop thought it was finished.
;-----------------------------------------------------------------------
repair_walk:
        pushad
        push edx                        ; [esp + 8] = depth
        push ebx                        ; [esp + 4] = this directory's LBA
        push ecx                        ; [esp + 0] = this directory's sectors
        cmp edx, REPAIR_MAX_DEPTH
        ja .rw_too_deep
        test ecx, ecx
        jz .rw_unreadable               ; a zero-sector read is not a read

        mov ecx, [esp]                  ; sectors
        mov eax, [esp + 4]              ; LBA
        mov edi, hbfs_dir_buf
        call blk_cache_read
        jc .rw_unreadable

        ; A v4 directory is a checksummed run. Walking a torn one would claim
        ; blocks named by garbage, so it is refused before it is parsed.
        cmp dword [hbfs_super_buf], HBFS4_MAGIC
        jne .rw_verified
        mov ecx, [esp]
        shl ecx, 9
        push ebx
        push edx
        mov eax, hbfs_dir_buf
        call hbfs_verify_run
        pop edx
        pop ebx
        jc .rw_unreadable
.rw_verified:
        ; The walk only reads. Keep every directory it touches out of the
        ; shell's cached view of one, or the next command lists a directory the
        ; operator never entered.
        mov dword [dir_cache_lba], 0xFFFFFFFE

        mov eax, [esp]
        shl eax, 9                      ; sectors -> bytes
        xor edx, edx
        push ecx
        mov ecx, HBFS_DIR_ENTRY_SIZE
        div ecx                         ; bytes / 288 = slots
        pop ecx
        mov ebp, eax                    ; EBP = slots
        xor esi, esi                    ; ESI = slot index

.rw_loop:
        cmp esi, ebp
        jge .rw_done
        mov eax, esi
        imul eax, HBFS_DIR_ENTRY_SIZE
        lea edi, [hbfs_dir_buf + eax]
        cmp byte [edi + HBFS_DE_TYPE], FTYPE_FREE
        je .rw_next
        call repair_entry               ; EAX = child LBA, ECX = its sectors
        test eax, eax
        jz .rw_next
        mov edx, [esp + 8]              ; this frame's depth
        inc edx
        push ebp
        push esi
        mov ebx, eax
        call repair_walk
        pop esi
        pop ebp
        ; The child owned hbfs_dir_buf: read this directory again before the
        ; next slot is examined.
        mov eax, [esp + 4]
        mov ecx, [esp]
        mov edi, hbfs_dir_buf
        call blk_cache_read
        jc .rw_unreadable
.rw_next:
        inc esi
        jmp .rw_loop

.rw_too_deep:
        inc dword [repair_bad]
        jmp .rw_exit
.rw_unreadable:
        inc dword [repair_bad]
        jmp .rw_exit
.rw_done:
.rw_exit:
        add esp, 12
        popad
        ret

;-----------------------------------------------------------------------
; repair_snapshot - claim what a live snapshot is holding
;   In: nothing; the loaded snapshot state is the subject
;
; A snapshot's record and every block it saved are allocated and referenced by
; nothing in the tree - the map is the only thing that names them. A repair that
; did not know that would call them leaks and hand them to the next write, which
; is the one way a snapshot can be destroyed without being dropped.
;-----------------------------------------------------------------------
repair_snapshot:
        pushad
        cmp dword [hbfs_snap_active], 0
        je .rsnap_done
        mov eax, [hbfs_snap_block]
        test eax, eax
        jz .rsnap_done
        mov ecx, HBFS_SNAP_BLOCKS
        call repair_claim
        xor ebx, ebx
.rsnap_loop:
        cmp ebx, [hbfs_snap_count]
        jae .rsnap_done
        mov eax, ebx
        shl eax, 3
        mov esi, hbfs_snap_map
        add esi, eax
        mov eax, [esi + 4]             ; saved LBA
        sub eax, HBFS_DATA_START
        jb .rsnap_next
        shr eax, 3
        mov ecx, 1
        call repair_claim
.rsnap_next:
        inc ebx
        jmp .rsnap_loop
.rsnap_done:
        popad
        ret

;-----------------------------------------------------------------------
; repair_popcount - how many blocks the resident bitmap says are taken
;   Out: EAX
;-----------------------------------------------------------------------
repair_popcount:
        push esi
        push ecx
        push edx
        mov esi, hbfs_bitmap_buf
        mov ecx, HBFS_BITMAP_SIZE
        ; A v4 run ends with a CRC-32C in its last four bytes. Those bytes are
        ; not blocks, and counting their bits made every v4 volume look as if
        ; it had a dozen leaked allocations.
        cmp dword [hbfs_super_buf], HBFS4_MAGIC
        jne .rp_size
        sub ecx, HBFS4_RUN_CHECKSUM_BYTES
.rp_size:
        xor edx, edx
.rp_byte:
        mov al, [esi]
        inc esi
        test al, al
        jz .rp_next
.rp_bit:
        test al, 1
        jz .rp_skip
        inc edx
.rp_skip:
        shr al, 1
        jnz .rp_bit
.rp_next:
        dec ecx
        jnz .rp_byte
        mov eax, edx
        pop edx
        pop ecx
        pop esi
        ret

;-----------------------------------------------------------------------
; repair_pass - one whole-tree pass in the current repair_mode
;-----------------------------------------------------------------------
repair_pass:
        ; The journal lives in the first blocks of the data area and is
        ; allocated in the bitmap even though no entry references it. Leaving
        ; it out of the reference would free it and then hand it to a file.
        xor eax, eax
        mov ecx, HBFS_JOURNAL_BLOCKS
        call repair_claim
        call repair_snapshot
        mov ebx, HBFS_ROOT_DIR_START
        mov ecx, HBFS_ROOT_DIR_SECTS
        xor edx, edx
        call repair_walk
        ret

;-----------------------------------------------------------------------
; repair_guard_check - fail closed when the bitmap cannot be trusted
;   Called at mount, before any boot writer can allocate. The same walk
;   `repair` uses decides whether every live claim is backed by a set bit;
;   if not, allocation is refused until an operator runs `repair fix`.
;   Nothing is written: the resident bitmap is restored afterwards.
;-----------------------------------------------------------------------
repair_guard_check:
        pushad
        mov dword [hbfs_alloc_guard], 0
        call hbfs_require_mounted
        jc .rgc_done
        call hbfs_load_bitmap
        jc .rgc_unreadable
        mov dword [repair_ref_total], 0
        mov dword [repair_missing], 0
        mov dword [repair_bad], 0
        mov dword [repair_shared], 0
        mov dword [repair_entries], 0
        mov dword [repair_mode], 0
        call repair_pass
        mov eax, [repair_missing]
        add eax, [repair_bad]
        test eax, eax
        jz .rgc_restore
        mov dword [hbfs_alloc_guard], 1
.rgc_restore:
        mov dword [hbfs_bitmap_valid], 0
        call hbfs_load_bitmap
        jc .rgc_unreadable
        mov dword [dir_cache_lba], 0xFFFFFFFF
        jmp .rgc_done
.rgc_unreadable:
        mov dword [hbfs_bitmap_valid], 0
        mov dword [hbfs_alloc_guard], 1
        mov dword [dir_cache_lba], 0xFFFFFFFF
.rgc_done:
        popad
        ret

;-----------------------------------------------------------------------
; repair_scan - read the volume, walk it twice, leave the counts filled in
;   Out: EAX = 0 ok, -1 refused or unreadable
;-----------------------------------------------------------------------
repair_scan:
        call hbfs_require_writable
        jc .rs_refused
        ; Every counter below is accumulated by the walk, and a walk is not the
        ; only one this boot will run: `repair` twice is a supported thing to
        ; type, and a fix runs the walk twice itself. They are cleared here
        ; rather than only at declaration, or the second run adds its counts to
        ; the first and a healthy volume is reported as having twice the entries
        ; and every block claimed twice.
        mov dword [repair_ref_total], 0
        mov dword [repair_missing],   0
        mov dword [repair_bad],       0
        mov dword [repair_shared],    0
        mov dword [repair_entries],   0
        call hbfs_load_bitmap
        jc .rs_unreadable
        call repair_popcount
        mov [repair_alloc_before], eax

        ; The free count in the superblock has to describe this bitmap. A
        ; volume whose count is off is not clean - the next allocation trusts
        ; the count - and a fix rewrites it, so it is an issue, not damage.
        mov dword [repair_count_bad], 0
        mov ecx, [hbfs_total_blocks]
        sub ecx, eax                            ; what the bitmap implies
        cmp ecx, [hbfs_super_buf + 12]
        je .rs_count_ok
        mov dword [repair_count_bad], 1
.rs_count_ok:

        mov dword [repair_mode], 0
        call repair_pass
        call repair_popcount                ; what is left set: the leaks
        mov [repair_orphans], eax

        ; Blocks claimed more than once. The arithmetic this used to do -
        ; claims, less the blocks the bitmap held and the tree referenced, less
        ; the claims whose bit was free - cannot see a second owner when the
        ; bitmap also had that block marked free: two claims on a freed block
        ; look exactly like one claim on a freed block and one on an allocated
        ; one, so a volume with two files sharing a block was reported as
        ; `shared 0` and then "repaired" into the same shared state.
        ;
        ; Walk the tree again into a zeroed bitmap instead. The rebuild pass
        ; sets one bit per claim, so a claim that finds its bit already set is
        ; a second owner, whatever the disk's bitmap said. `repair_bad` is
        ; saved because that walk can find a damaged entry again; the counters
        ; the first pass owns (entries, claims, missing) are not touched by
        ; mode 1 at all.
        mov eax, [repair_bad]
        mov [.rs_bad], eax
        mov edi, hbfs_bitmap_buf
        mov ecx, HBFS_BITMAP_SIZE / 4
        xor eax, eax
        cld
        rep stosd
        mov dword [repair_shared], 0
        ; Count this pass independently before combining the two verdicts.
        mov dword [repair_bad], 0
        mov dword [repair_mode], 1
        call repair_pass
        ; Keep any error detected by either pass. Do not double count a
        ; persistent defect, but never discard a second-pass read failure.
        mov eax, [.rs_bad]
        cmp eax, [repair_bad]
        cmovb eax, [repair_bad]
        mov [repair_bad], eax

        ; A check-only run stops here: the walk cleared referenced bits in the
        ; resident bitmap, so the only thing left to do is put the disk's own
        ; bitmap back in memory. Marking it invalid is not enough - hbfs_sync
        ; writes that buffer without asking whether it is valid, so leaving the
        ; cleared copy behind hands the next write a bitmap with live blocks
        ; marked free. Read it back instead.
        cmp dword [repair_fix_wanted], 0
        je .rs_reload
        ; A refused fix must restore the original bitmap too.
        cmp dword [repair_bad], 0
        jne .rs_reload
        cmp dword [repair_shared], 0
        jne .rs_reload

        ; A fix rebuilds the bitmap from the same walk, so the buffer already
        ; holds what the volume should say: one bit per referenced block.
        call repair_popcount
        mov [repair_expected], eax
        jmp .rs_done

.rs_reload:
        mov dword [hbfs_bitmap_valid], 0
        call hbfs_load_bitmap
        jc .rs_unreadable
        jmp .rs_done
.rs_done:
        mov eax, [repair_bad]
        add eax, [repair_shared]
        add eax, [repair_missing]
        add eax, [repair_orphans]
        add eax, [repair_count_bad]
        test eax, eax
        jnz .rs_keep_guard
        mov dword [hbfs_alloc_guard], 0
.rs_keep_guard:
        mov dword [hbfs_bitmap_valid], 0    ; RAM no longer matches the disk
        xor eax, eax
        ret
.rs_refused:
        mov eax, -1
        ret
.rs_unreadable:
        mov eax, -1
        ret
.rs_bad: dd 0

;-----------------------------------------------------------------------
; repair_apply - write the repaired bitmap and the free count, then prove the
; bitmap that landed is the one that was intended
;   Out: EAX = 0 written and verified, -1 failed
;-----------------------------------------------------------------------
repair_apply:
        pushad
        ; A repair is a metadata transaction too. Writing all 128 bitmap
        ; sectors without a journal let a crash leave a v4 checksum and the
        ; superblock free count inconsistent. The undo log is deliberately
        ; small: log only sectors whose contents actually change, including
        ; the v4 checksum trailer, and refuse/roll back if the log fills.
        ; cmd_repair has already refused active snapshots.
        call hbfs_journal_begin
        jc .ra_fail
        cmp dword [hbfs_super_buf], HBFS4_MAGIC
        jne .ra_stamped
        mov eax, hbfs_bitmap_buf
        mov ecx, HBFS_BITMAP_SIZE
        call hbfs_stamp_run
.ra_stamped:
        mov dword [.ra_lba], HBFS_BITMAP_START
        mov dword [.ra_offset], 0
.ra_sector:
        mov eax, [.ra_lba]
        mov ecx, 1
        mov edi, hbfs_block_buf
        call ata_read_sectors
        jc .ra_fail
        mov esi, hbfs_bitmap_buf
        add esi, [.ra_offset]
        mov edi, hbfs_block_buf
        mov ecx, 512 / 4
        cld
        repe cmpsd
        je .ra_next
        mov eax, [.ra_lba]
        call hbfs_journal_log_sector
        jc .ra_fail
        mov eax, [.ra_lba]
        mov ecx, 1
        mov esi, hbfs_bitmap_buf
        add esi, [.ra_offset]
        call ata_write_sectors
        jc .ra_fail
.ra_next:
        inc dword [.ra_lba]
        add dword [.ra_offset], 512
        cmp dword [.ra_offset], HBFS_BITMAP_SIZE
        jb .ra_sector

        ; Read it back while the undo transaction is still open.
        mov dword [hbfs_bitmap_valid], 0
        call hbfs_load_bitmap
        jc .ra_fail
        call repair_popcount
        cmp eax, [repair_expected]
        jne .ra_fail

        ; Free count = what the bitmap says is free, and no entry can argue
        mov ecx, [hbfs_total_blocks]
        sub ecx, eax
        mov [hbfs_super_buf + 12], ecx
        mov eax, HBFS_SUPERBLOCK_LBA
        mov ecx, 1
        mov esi, hbfs_super_buf
        call hbfs_meta_write
        jc .ra_fail

        ; Prove the result instead of assuming it. Walk the volume again from
        ; the bitmap that just landed: a claim that no longer matches, or a
        ; block left allocated by nothing, means this was not a repair and the
        ; caller must not report one.
        mov eax, [repair_entries]
        mov [.ra_entries], eax
        mov eax, [repair_ref_total]
        mov [.ra_ref], eax
        mov dword [hbfs_bitmap_valid], 0
        call hbfs_load_bitmap
        jc .ra_fail
        mov dword [repair_bad], 0
        mov dword [repair_missing], 0
        mov dword [repair_mode], 0
        call repair_pass
        call repair_popcount
        mov [repair_orphans], eax
        mov eax, [.ra_entries]
        mov [repair_entries], eax
        mov eax, [.ra_ref]
        mov [repair_ref_total], eax
        mov dword [hbfs_bitmap_valid], 0
        call hbfs_load_bitmap                 ; the walk cleared bits in the copy
        jc .ra_fail
        mov ecx, [hbfs_total_blocks]
        sub ecx, [repair_expected]
        cmp ecx, [hbfs_super_buf + 12]
        jne .ra_fail
        mov eax, [repair_bad]
        add eax, [repair_missing]
        add eax, [repair_orphans]
        jnz .ra_fail

        ; Commit only after both metadata runs and the ownership walk agree.
        call hbfs_journal_commit
        jc .ra_fail
        ; The bitmap now matches the tree, so allocation may resume without
        ; a reboot.
        mov dword [hbfs_alloc_guard], 0
        mov dword [esp + 28], 0
        popad
        ret
.ra_fail:
        ; Abort is safe if no transaction is open; commit failures that
        ; require mount recovery latch the volume read-only instead.
        call hbfs_journal_abort
        mov dword [hbfs_alloc_guard], 1
        mov dword [hbfs_bitmap_valid], 0
        mov dword [esp + 28], -1
        popad
        ret
.ra_entries: dd 0
.ra_ref:     dd 0
.ra_lba:     dd 0
.ra_offset:  dd 0

;-----------------------------------------------------------------------
; repair_discard_journal - give up on a log that cannot be replayed
;   A pre-image that was torn when the machine died cannot be applied, so the
;   transaction it belongs to can never be undone. Zeroing the log says so out
;   loud: the volume mounts clean, and whatever that transaction had half
;   written is the next check's problem rather than a replay's guess.
;   Out: EAX = 0 discarded, -1 failed
;-----------------------------------------------------------------------
repair_discard_journal:
        pushad
        ; Nothing to give up on: say so rather than rewriting a clean log.
        mov eax, [hbfs_super_buf + HBFS_SB_JRNL_STATE]
        test eax, eax
        jnz .rdj_dirty
        mov eax, [hbfs_journal_dirty]
        test eax, eax
        jnz .rdj_dirty
        mov dword [esp + 28], 1         ; nothing to discard
        popad
        ret
.rdj_dirty:
        mov edi, hbfs_block_buf
        mov ecx, HBFS_BLOCK_SIZE / 4
        xor eax, eax
        cld
        rep stosd
        mov dword [.rdj_left], HBFS_JOURNAL_BLOCKS
        mov dword [.rdj_lba], HBFS_JOURNAL_LBA
.rdj_write:
        mov eax, [.rdj_lba]
        mov ecx, HBFS_SECTORS_PER_BLK
        mov esi, hbfs_block_buf
        call hbfs_meta_write
        jc .rdj_fail
        add dword [.rdj_lba], HBFS_SECTORS_PER_BLK
        dec dword [.rdj_left]
        jnz .rdj_write

        mov dword [hbfs_super_buf + HBFS_SB_JRNL_STATE], 0
        mov dword [hbfs_super_buf + HBFS_SB_JRNL_PTR], 0
        mov dword [hbfs_journal_dirty], 0
        mov dword [hbfs_journal_depth], 0
        mov dword [hbfs_journal_failed], 0
        mov dword [hbfs_journal_ptr], 0
        call hbfs_write_superblock
        mov dword [esp + 28], 0         ; discarded
        popad
        ret
.rdj_fail:
        mov dword [esp + 28], -1
        popad
        ret
.rdj_left: dd 0
.rdj_lba:  dd 0

;-----------------------------------------------------------------------
; repair_report - print the counts, then the verdict
;   In : DL = 1 when the bitmap was written
;-----------------------------------------------------------------------
repair_report:
        pushad
        mov byte [.rr_fixed], dl
        mov esi, msg_repair_hdr
        call vga_print
        mov esi, msg_repair_entries
        call vga_print
        mov eax, [repair_entries]
        call vga_print_dec
        mov esi, msg_repair_blocks
        call vga_print
        mov eax, [repair_ref_total]
        call vga_print_dec

        mov esi, msg_repair_leaks
        call vga_print
        mov eax, [repair_orphans]
        call vga_print_dec
        mov esi, msg_repair_shared
        call vga_print
        mov eax, [repair_shared]
        call vga_print_dec
        mov esi, msg_repair_bad
        call vga_print
        mov eax, [repair_bad]
        call vga_print_dec

        mov esi, msg_repair_lost
        call vga_print
        mov eax, [repair_missing]
        call vga_print_dec
        mov esi, msg_repair_count
        call vga_print
        mov eax, [repair_count_bad]
        call vga_print_dec

        ; Veto: a volume with a damaged entry or a shared block is not called
        ; clean even when its bitmap now adds up.
        mov al, 0x0A
        call vga_putchar
        mov eax, [repair_bad]
        add eax, [repair_shared]
        jnz .rr_trouble

        mov eax, [repair_missing]
        add eax, [repair_orphans]
        add eax, [repair_count_bad]
        jnz .rr_issues

        ; Nothing is wrong now. Whether this run repaired the volume or only
        ; read a healthy one is what the written flag says.
        cmp byte [.rr_fixed], 0
        je .rr_clean
        mov esi, msg_repair_fixed
        call vga_print
        jmp .rr_done
.rr_clean:
        mov esi, msg_repair_clean
        call vga_print
        jmp .rr_done
.rr_issues:
        cmp byte [.rr_fixed], 0
        je .rr_check_only
        mov esi, msg_repair_fixed
        call vga_print
        jmp .rr_done
.rr_check_only:
        mov esi, msg_repair_issues
        call vga_print
        jmp .rr_done
.rr_trouble:
        mov esi, msg_repair_trouble
        call vga_print
.rr_done:
        popad
        ret
.rr_fixed: db 0

repair_cmd_fix:     db "fix", 0
repair_cmd_journal: db "journal", 0

msg_repair_hdr:      db "repair ", 0
msg_repair_entries:  db "entries ", 0
msg_repair_blocks:   db "  blocks ", 0
msg_repair_leaks:    db "  leaks ", 0
msg_repair_shared:   db "  shared ", 0
msg_repair_bad:      db "  bad ", 0
msg_repair_lost:     db "  lost ", 0
msg_repair_count:    db "  count ", 0
msg_repair_clean:    db "REPAIR_CLEAN", 0x0A, 0
msg_repair_fixed:    db "REPAIR_FIXED", 0x0A, 0
msg_repair_issues:   db "REPAIR_ISSUES", 0x0A, 0
msg_repair_trouble:  db "REPAIR_TROUBLE", 0x0A, 0
msg_repair_refused:  db "repair: volume is read-only", 0x0A, 0
msg_repair_writebad: db "repair: rewrite failed", 0x0A, 0
msg_repair_snapshot: db "repair: snapshot active; save needed files, then snapshot drop and repair fix", 0x0A, 0
msg_repair_jrnl:     db "journal discarded", 0x0A, 0
msg_repair_jrnlbad:  db "repair: journal failed", 0x0A, 0
msg_repair_jrnl_clean: db "journal is already clean", 0x0A, 0

;-----------------------------------------------------------------------
; cmd_repair - the `repair` shell command
;   repair           check and report
;   repair fix       check, rewrite the bitmap and the free count
;   repair journal   discard a log that cannot be replayed
;-----------------------------------------------------------------------
cmd_repair:
        pushad
        call skip_spaces
        mov edi, repair_cmd_journal
        call str_starts_with            ; CF set = match, ESI past the word
        jc .rp_journal
        mov edi, repair_cmd_fix
        call str_starts_with
        jc .rp_fix
        xor edx, edx
        jmp .rp_check

.rp_journal:
        call repair_discard_journal
        cmp eax, 0
        je .rp_journal_done
        js .rp_journal_failed
        mov esi, msg_repair_jrnl_clean
        call vga_print
        popad
        ret
.rp_journal_done:
        mov esi, msg_repair_jrnl
        call vga_print
        popad
        ret
.rp_journal_failed:
        call vga_set_error
        mov esi, msg_repair_jrnlbad
        call vga_print
        call vga_reset_color
        popad
        ret

.rp_check:
        mov dword [repair_fix_wanted], edx
        call repair_scan
        test eax, eax
        jnz .rp_refused
        cmp dword [repair_fix_wanted], 0
        je .rp_report_only
        ; Fixing a volume whose entries are damaged would only make the next
        ; check agree with the damage, so refuse and say what is wrong.
        mov eax, [repair_bad]
        add eax, [repair_shared]
        jnz .rp_report_only
        ; Nothing to write: a healthy volume is reported as clean, not as one
        ; that was repaired. Writing the same bitmap back would make `repair
        ; fix` claim work it did not do.
        mov eax, [repair_missing]
        add eax, [repair_orphans]
        add eax, [repair_count_bad]
        jz .rp_report_only
        ; Rewriting bitmap sectors with a live snapshot may need a COW
        ; allocation. The old bitmap is untrusted and the rebuilt bitmap is
        ; not durable yet. Never allocate or silently discard a snapshot
        ; here. The operator may recover files from it, then explicitly drop
        ; it without freeing any blocks and retry the ownership scan.
        cmp dword [hbfs_snap_active], 0
        jne .rp_snapshot_refused
        call repair_apply
        test eax, eax
        jnz .rp_write_failed
        mov edx, 1
        jmp .rp_report_only_edx
.rp_report_only:
        xor edx, edx
.rp_report_only_edx:
        call repair_report
        popad
        ret
.rp_fix:
        mov edx, 1
        jmp .rp_check

.rp_snapshot_refused:
        mov dword [hbfs_alloc_guard], 1
        mov dword [hbfs_bitmap_valid], 0
        call hbfs_load_bitmap
        mov esi, msg_repair_snapshot
        call vga_print
        popad
        ret
.rp_refused:
        call vga_set_error
        mov esi, msg_repair_refused
        call vga_print
        call vga_reset_color
        popad
        ret
.rp_write_failed:
        call vga_set_error
        mov esi, msg_repair_writebad
        call vga_print
        call vga_reset_color
        popad
        ret
