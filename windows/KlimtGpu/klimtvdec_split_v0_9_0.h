// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtvdec_split_v0_9_0.h - cuts one packet of a video file into the single frames the decoder wants (pIMP).

  AV1 and VP9 put several frames into one packet: hidden reference frames first, then the one that is shown.  The phone's
  decoder takes exactly one frame per call, so a program sends the pieces one after the other, all with the same Cookie;
  only the shown frame comes back.
    AV1  a piece ends with a frame (OBU type 6), a "show existing frame" header (type 3), or the last tile group (type 4)
    VP9  the superframe index at the end of the packet lists the sizes
  H.264 / HEVC: a packet is one picture already.
  From the public AV1 and VP9 bitstream specifications.
*/
#ifndef KLIMTVDEC_SPLIT_V0_9_0_H
#define KLIMTVDEC_SPLIT_V0_9_0_H

#define KV_MAX_PIECES 32

/* Ofs[] / Len[] = the pieces.  Returns their number, 0 = the packet is damaged. */
static unsigned
KvSplit (unsigned Codec, const unsigned char *P, unsigned Size, unsigned *Ofs, unsigned *Len)
{
    unsigned  n = 0, i, k, At, Start, Type, HasSize, Ext, Open, Marker, Frames, Mag, Total, s;
    unsigned  long long Obu;

    if ((Size == 0) || (P == 0)) {
        return 0;
    }

    if (Codec == 5) {                                  /* VP9 */
        Marker = P[Size - 1];
        if ((Marker & 0xE0) == 0xC0) {
            Frames = (Marker & 7) + 1;
            Mag    = ((Marker >> 3) & 3) + 1;
            Total  = 2 + Mag * Frames;
            if ((Size > Total) && (P[Size - Total] == Marker)) {
                At = Size - Total + 1;
                for (i = 0, Start = 0; i < Frames; i++) {
                    for (k = 0, s = 0; k < Mag; k++) {
                        s |= (unsigned)P[At++] << (8 * k);
                    }

                    if (s > Size - Total - Start) {
                        return 0;
                    }

                    if (s != 0) {
                        Ofs[n]   = Start;
                        Len[n++] = s;
                    }

                    Start += s;
                }

                return n;
            }
        }
    } else if (Codec == 12) {                          /* AV1, low overhead format */
        Start = 0;
        At    = 0;
        Open  = 0;                                     /* a frame header is waiting for its tile groups */
        while (At < Size) {
            s       = At;
            Type    = (P[At] >> 3) & 15;
            Ext     = (P[At] >> 2) & 1;
            HasSize = (P[At] >> 1) & 1;
            At     += 1 + Ext;
            if (At > Size) {
                return 0;
            }

            if (HasSize) {
                for (i = 0, Obu = 0; ; i++) {
                    if ((At >= Size) || (i > 7)) {
                        return 0;
                    }

                    Obu |= (unsigned long long)(P[At] & 0x7F) << (7 * i);
                    if ((P[At++] & 0x80) == 0) {
                        break;
                    }
                }

                if (Obu > Size - At) {
                    return 0;
                }
            } else {
                Obu = Size - At;
            }

            /* a new frame, or anything that is no tile group, ends a frame made of tile groups */
            if (Open && (Type != 4) && (Type != 7) && (Type != 15) && (Type != 5)) {
                if (n >= KV_MAX_PIECES) {
                    return 0;
                }

                Ofs[n]   = Start;
                Len[n++] = s - Start;
                Start    = s;
                Open     = 0;
            }

            if (Type == 3) {
                Open = ((Obu != 0) && ((P[At] & 0x80) != 0)) ? 2 : 1;          /* 2 = show_existing_frame: complete by itself */
            }

            At += (unsigned)Obu;
            if ((Type == 6) || (Open == 2)) {
                if (n >= KV_MAX_PIECES) {
                    return 0;
                }

                Ofs[n]   = Start;
                Len[n++] = At - Start;
                Start    = At;
                Open     = 0;
            }
        }

        if (Open) {
            if (n >= KV_MAX_PIECES) {
                return 0;
            }

            Ofs[n]   = Start;
            Len[n++] = Size - Start;
        } else if ((Start < Size) && (n != 0)) {
            Len[n - 1] += Size - Start;                /* padding or metadata at the end */
        }

        if (n != 0) {
            return n;
        }
    }

    Ofs[0] = 0;
    Len[0] = Size;
    return 1;
}

#endif
