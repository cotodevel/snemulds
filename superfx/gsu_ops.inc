/*
 * Body of one iteration of the interpreter loop: the opcode 'op' is decoded
 * and executed. Included by gsu_run() and gsu_asm_exec() (gsu.c), which give
 * the same locals. Leaves through 'continue' (prefix kept), 'goto write_back'
 * (STOP) or by falling through the end (prefix state consumed).
 */
        switch (op)
        {
        /* ---------------- control ---------------- */
        case 0x00:  /* STOP */
            sfr &= ~(uint32_t)GSU_SFR_G;
            if (!irq_masked)
                sfr |= GSU_SFR_IRQ;
            por = 0;
            pipe = 0x01;
            mode = 0; sreg = 0; dreg = 0;
            left--;
            goto write_back;

        case 0x01:  /* NOP */
            break;

        case 0x02:  /* CACHE */
            cbr = r[15] & 0xFFF0;
            cache_on = 1;
            break;

        case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0A:
        case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:
        {
            /* BRA BGE BLT BNE BEQ BPL BMI BCC BCS BVC BVS */
            uint32_t taken, disp;

            switch (op)
            {
            default:   taken = 1; break;
            case 0x06: taken = FLAG_S == (ov != 0); break;
            case 0x07: taken = FLAG_S != (ov != 0); break;
            case 0x08: taken = !FLAG_Z; break;
            case 0x09: taken = FLAG_Z; break;
            case 0x0A: taken = !FLAG_S; break;
            case 0x0B: taken = FLAG_S; break;
            case 0x0C: taken = !cy; break;
            case 0x0D: taken = cy; break;
            case 0x0E: taken = !ov; break;
            case 0x0F: taken = ov != 0; break;
            }
            OPERAND(disp);
            if (taken)
                JUMP((pc - 1 + SEXT8(disp)) & 0xFFFF);
            continue;   /* a branch keeps the prefix state */
        }

        case 0x3C:  /* LOOP */
            r[12] = (r[12] - 1) & 0xFFFF;
            zs = r[12];
            if (r[12] != 0)
            {
                JUMP(r[13]);
                /* two very common loops are run as a block */
                if (pipe == 0x4C && code[pc] == 0x3C)
                {
                    const uint32_t screen = (nplanes << 8) | (height_mode << 4) | tile_shift;
                    uint32_t k = 0;

                    if (r[13] == 0xA75C)    /* the polygons of Star Fox */
                    {
                        poly_state ps;

                        ps.cy = cy;
                        ps.ov = ov;
                        k = poly_scanlines(r, left - 1, code + pc, colr, por, scbase, screen, &ps);
                        if (k != 0)
                        {
                            left -= k;
                            pipe = ps.pipe;
                            pc = ps.pc;
                            zs = ps.zs;
                            cy = ps.cy;
                            ov = ps.ov;
                        }
                    }
                    if (k == 0)
                    {
                        left -= 2 * plot_span(r, left - 1, code + pc, colr, por, scbase, screen);
                        zs = r[12];
                    }
                }
                else if (pipe == 0x4C && r[13] == 0xA4D2)
                {
                    /* the textures of Star Fox */
                    const uint32_t screen = (nplanes << 8) | (height_mode << 4) | tile_shift;
                    tex_state ts;
                    uint32_t k;

                    ts.cy = cy;
                    ts.ov = ov;
                    ts.rombuf = rombuf;
                    ts.colr = colr;
                    k = tex_span(r, left - 1, code + pc, romb, por, scbase, screen, &ts);
                    if (k != 0)
                    {
                        left -= k;
                        zs = ts.zs;
                        cy = ts.cy;
                        ov = ts.ov;
                        rombuf = ts.rombuf;
                        colr = ts.colr;
                    }
                }
                else if ((pipe == 0xDB && r[13] == 0x896A) || (pipe == 0x90 && r[13] == 0x8A6B))
                {
                    /* the vertices of Star Fox */
                    vtx_state vs;
                    uint32_t k;

                    vs.cy = cy;
                    vs.ov = ov;
                    vs.rombuf = rombuf;
                    vs.lastram = lastram;
                    if (pipe == 0xDB)
                        k = vtx_rotate(r, left - 1, code + pc, ram, rammask, rambase, romb, &vs);
                    else
                        k = vtx_project(r, left - 1, code + pc, ram, rammask, rambase, romb, &vs);
                    if (k != 0)
                    {
                        left -= k;
                        zs = vs.zs;
                        cy = vs.cy;
                        ov = vs.ov;
                        rombuf = vs.rombuf;
                        lastram = vs.lastram;
                    }
                }
                else if (pipe == 0xD1 && code[pc] == 0x31)
                {
                    uint32_t k = fill_words(r, left - 1, code + pc, rambase);

                    if (k != 0)
                    {
                        left -= k * 4;
                        lastram = r[1] - 1;
                        zs = r[12];
                    }
                }
            }
            break;

        case 0x98: case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D:
            if (mode & MODE_ALT1)
            {
                /* LJMP: bank from Rn, address from the source register */
                pbr = r[n] & 0x7F;
                prg = &gsu.blk[pbr * 2];
                JUMP(r[sreg]);
                cbr = pc & 0xFFF0;
                cache_on = 1;
            }
            else
            {
                JUMP(r[n]); /* JMP */
            }
            break;

        case 0x91: case 0x92: case 0x93: case 0x94:  /* LINK #n */
            r[11] = (r[15] + n) & 0xFFFF;
            break;

        /* ---------------- prefixes ---------------- */
        CASE_16(0x10):  /* TO Rn, or MOVE Rn,Rs after WITH */
            if (mode & MODE_B)
            {
                SET_REG(n, r[sreg]);
            }
            dreg = n;
            continue;

        CASE_16(0x20):  /* WITH Rn */
            sreg = dreg = n;
            mode |= MODE_B;
            continue;

        CASE_16(0xB0):  /* FROM Rn, or MOVES Rd,Rn after WITH */
            if (mode & MODE_B)
            {
                v = r[n];
                zs = v;
                ov = v & 0x80;
                SET_REG(dreg, v);
            }
            sreg = n;
            continue;

        case 0x3D:  /* ALT1 */
        case 0x3E:  /* ALT2 */
        case 0x3F:  /* ALT3 */
            mode = (mode | (op - 0x3C)) & ~(uint32_t)MODE_B;
            continue;

        /* ---------------- shifts, single operand ---------------- */
        case 0x03:  /* LSR */
            s = r[sreg];
            cy = s & 1;
            v = s >> 1;
            zs = v;
            SET_REG(dreg, v);

        case 0x04:  /* ROL */
            s = r[sreg];
            v = ((s << 1) | cy) & 0xFFFF;
            cy = s >> 15;
            zs = v;
            SET_REG(dreg, v);

        case 0x97:  /* ROR */
            s = r[sreg];
            v = (s >> 1) | (cy << 15);
            cy = s & 1;
            zs = v;
            SET_REG(dreg, v);

        case 0x96:  /* ASR, DIV2 (ALT1: -1 gives 0) */
            s = r[sreg];
            cy = s & 1;
            v = (uint32_t)(SEXT16(s) >> 1) & 0xFFFF;
#ifdef GSU_LEGACY_COMPAT
            if ((mode & MODE_ALT1) && v == 0xFFFF)  /* -2 gives 0 as well */
#else
            if ((mode & MODE_ALT1) && s == 0xFFFF)
#endif
                v = 0;
            zs = v;
            SET_REG(dreg, v);

        case 0x4D:  /* SWAP */
            s = r[sreg];
            v = ((s << 8) | (s >> 8)) & 0xFFFF;
            zs = v;
            SET_REG(dreg, v);

        case 0x4F:  /* NOT */
            v = ~(uint32_t)r[sreg] & 0xFFFF;
            zs = v;
            SET_REG(dreg, v);

        case 0x95:  /* SEX */
            v = SEXT8(r[sreg]) & 0xFFFF;
            zs = v;
            SET_REG(dreg, v);

        case 0x9E:  /* LOB */
            v = r[sreg] & 0xFF;
            zs = v << 8;
            SET_REG(dreg, v);

        case 0xC0:  /* HIB */
            v = r[sreg] >> 8;
            zs = v << 8;
            SET_REG(dreg, v);

        case 0x70:  /* MERGE */
            v = (r[7] & 0xFF00) | (r[8] >> 8);
            ov = v & 0xC0C0;
            cy = (v & 0xE0E0) != 0;
            zs = ((v & 0xF0F0) ? 0 : 1) | ((v & 0x8080) ? 0x10000 : 0);
            SET_REG(dreg, v);

        /* ---------------- arithmetic and logic ---------------- */
        CASE_16(0x50):  /* ADD Rn, ADC Rn, ADD #n, ADC #n */
            s = r[sreg];
            o = (mode & MODE_ALT2) ? n : r[n];
            v = s + o + ((mode & MODE_ALT1) ? cy : 0);
            cy = v >> 16;
            ov = ~(s ^ o) & (s ^ v) & 0x8000;
            v &= 0xFFFF;
            zs = v;
            SET_REG(dreg, v);

        CASE_16(0x60):  /* SUB Rn, SBC Rn, SUB #n, CMP Rn */
            s = r[sreg];
            o = ((mode & 3) == MODE_ALT2) ? n : r[n];
            v = s - o - (((mode & 3) == MODE_ALT1) ? (cy ^ 1) : 0);
            cy = ((v >> 16) & 1) ^ 1;
            ov = (s ^ o) & (s ^ v) & 0x8000;
            v &= 0xFFFF;
            zs = v;
            if ((mode & 3) != 3)
                SET_REG(dreg, v);
            break;

        CASE_1_TO_15(0x70):  /* AND Rn, BIC Rn, AND #n, BIC #n */
            o = (mode & MODE_ALT2) ? n : r[n];
#ifdef GSU_LEGACY_COMPAT
            if ((mode & 3) == 3)    /* BIC Rn behaves as AND Rn */
#else
            if (mode & MODE_ALT1)
#endif
                o = ~o;
            v = r[sreg] & o & 0xFFFF;
            zs = v;
            SET_REG(dreg, v);

        CASE_1_TO_15(0xC0):  /* OR Rn, XOR Rn, OR #n, XOR #n */
            o = (mode & MODE_ALT2) ? n : r[n];
            v = (mode & MODE_ALT1) ? (r[sreg] ^ o) : (r[sreg] | o);
            zs = v;
            SET_REG(dreg, v);

        CASE_0_TO_14(0xD0):  /* INC Rn */
            v = (r[n] + 1u) & 0xFFFF;
            zs = v;
            SET_REG(n, v);

        CASE_0_TO_14(0xE0):  /* DEC Rn */
            v = (r[n] - 1u) & 0xFFFF;
            zs = v;
            SET_REG(n, v);

        CASE_16(0x80):  /* MULT Rn, UMULT Rn, MULT #n, UMULT #n: 8x8 */
            s = r[sreg];
            o = (mode & MODE_ALT2) ? n : r[n];
            if (mode & MODE_ALT1)
                v = (s & 0xFF) * (o & 0xFF);
            else
                v = (uint32_t)((int32_t)SEXT8(s) * (int32_t)SEXT8(o)) & 0xFFFF;
            zs = v;
            SET_REG(dreg, v);

        case 0x9F:  /* FMULT, LMULT: 16x16 signed, by R6 */
        {
            uint32_t product = (uint32_t)(SEXT16(r[sreg]) * SEXT16(r[6]));

            v = product >> 16;
            cy = (product >> 15) & 1;
            if (mode & MODE_ALT1)
            {
                /* LMULT: low word in R4, unless R4 is also the destination,
                   in which case the high word wins and gives the carry */
                r[4] = product & 0xFFFF;
                if (dreg == 4)
                    cy = (v >> 15) & 1;
            }
            zs = v;
            SET_REG(dreg, v);
        }

        /* ---------------- memory ---------------- */
        CASE_0_TO_11(0x30):  /* STW (Rn), STB (Rn) */
            s = r[sreg];
            o = r[n];
            lastram = o;
            RAM(o) = (uint8_t)s;
            if (!(mode & MODE_ALT1))
                RAM(o ^ 1) = (uint8_t)(s >> 8);
            break;

        CASE_0_TO_11(0x40):  /* LDW (Rn), LDB (Rn) */
            o = r[n];
            lastram = o;
            v = RAM(o);
            if (!(mode & MODE_ALT1))
                v |= (uint32_t)RAM(o ^ 1) << 8;
            SET_REG(dreg, v);

        case 0x90:  /* SBK: store back at the last RAM address used */
            s = r[sreg];
            RAM(lastram) = (uint8_t)s;
            RAM(lastram ^ 1) = (uint8_t)(s >> 8);
            break;

        CASE_16(0xA0):  /* IBT Rn,#pp / LMS Rn,(yy) / SMS (yy),Rn */
            OPERAND(o);
            if (mode & MODE_ALT1)
            {
                o <<= 1;
                lastram = o;
                v = RAM(o) | ((uint32_t)RAM(o + 1) << 8);
                SET_REG(n, v);
            }
            else if (mode & MODE_ALT2)
            {
                o <<= 1;
                lastram = o;
                RAM(o) = (uint8_t)r[n];
                RAM(o + 1) = (uint8_t)(r[n] >> 8);
            }
            else
            {
                SET_REG(n, SEXT8(o) & 0xFFFF);
            }
            break;

        CASE_16(0xF0):  /* IWT Rn,#xx / LM Rn,(xx) / SM (xx),Rn */
            OPERAND(o);
            OPERAND(v);
            o |= v << 8;
            if (mode & MODE_ALT1)
            {
                lastram = o;
                v = RAM(o) | ((uint32_t)RAM(o ^ 1) << 8);
                SET_REG(n, v);
            }
            else if (mode & MODE_ALT2)
            {
                lastram = o;
                RAM(o) = (uint8_t)r[n];
                RAM(o ^ 1) = (uint8_t)(r[n] >> 8);
            }
            else
            {
                SET_REG(n, o);
            }
            break;

        /* ---------------- ROM buffer, bank registers ---------------- */
        case 0xEF:  /* GETB, GETBH, GETBL, GETBS */
            switch (mode & 3)
            {
            default: v = rombuf; break;
            case 1:  v = (r[sreg] & 0x00FF) | (rombuf << 8); break;
            case 2:  v = (r[sreg] & 0xFF00) | rombuf; break;
            case 3:  v = SEXT8(rombuf) & 0xFFFF; break;
            }
            SET_REG(dreg, v);

        case 0xDF:  /* GETC, RAMB (ALT2), ROMB (ALT3) */
            if ((mode & 3) == 2)
            {
                rambase = (uint32_t)(r[sreg] & 3) << 16;
                break;
            }
            if ((mode & 3) == 3)
            {
                rombr = r[sreg] & 0x7F;
                romb = &gsu.blk[rombr * 2];
                break;
            }
            v = rombuf;
            goto set_colour;

        /* ---------------- plotting ---------------- */
        case 0x4E:  /* COLOR, CMODE (ALT1) */
            if (mode & MODE_ALT1)
            {
                por = r[sreg] & 0xFF;
                break;
            }
            v = r[sreg] & 0xFF;
        set_colour:
            if (por & POR_HIGH_NIBBLE)
                v = (v & 0xF0) | (v >> 4);
            if (por & POR_FREEZE_HIGH)
                colr = (colr & 0xF0) | (v & 0x0F);
            else
                colr = v;
            break;

        case 0x4C:  /* PLOT, RPIX (ALT1) */
        {
            const uint32_t x = r[1] & 0xFF;
            const uint32_t y = r[2] & 0xFF;
            const uint32_t a = scbase + pixel_offset(x, y, (por & POR_OBJ) ? 3 : height_mode, tile_shift);
            const uint32_t bit = 0x80u >> (x & 7);
            uint32_t p, c;

            if (mode & MODE_ALT1)
            {
                v = 0;
                for (p = 0; p < nplanes; p++)
                    if (VRAM(a + ((p >> 1) << 4) + (p & 1)) & bit)
                        v |= 1u << p;
#ifndef GSU_LEGACY_COMPAT
                zs = v;
#endif
                SET_REG(dreg, v);
            }

            r[1] = (r[1] + 1) & 0xFFFF;
            c = colr;
            if (nplanes != 8)
            {
                if ((por & POR_DITHER) && ((x ^ y) & 1))
                    c >>= 4;
                if (!(por & POR_TRANSPARENT) && !(c & 0x0F))
                    break;
            }
#ifdef GSU_LEGACY_COMPAT
            else if ((por & POR_OBJ) && !(por & POR_TRANSPARENT) && !(c & 0x0F))
                break;
#else
            else if (!(por & POR_TRANSPARENT)
                     && !(c & ((por & POR_FREEZE_HIGH) ? 0x0F : 0xFF)))
                break;      /* 256 colours: no dithering, 8 bit test */
#endif
            for (p = 0; p < nplanes; p++)
            {
                uint8_t *b = &VRAM(a + ((p >> 1) << 4) + (p & 1));

                if ((c >> p) & 1) *b |= (uint8_t)bit;
                else              *b &= (uint8_t)~bit;
            }
            break;
        }

        default:
            /* 0x3C..0x4B gaps etc. are all decoded above; nothing is left. */
            break;
        }

        goto end_of_instruction;

    r14_r15_written:
        if (i == 14)
            rombuf = ROM_BYTE(r[14]);
        else
            JUMP(r[15]);

    end_of_instruction:
        /* The prefix state is consumed. */
        mode = 0;
        sreg = 0;
        dreg = 0;
