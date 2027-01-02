// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2027 Ko_KO_CHICKEN
//
// KlimtModemCtl_v0_9.h - what the phone side program (klimtsms) and the driver say to each other over \\.\KlimtModemCtl.
//
#ifndef KLIMT_MODEM_CTL_H_
#define KLIMT_MODEM_CTL_H_

#define KMC_HEX_MAX       400U                     // one SMS as hex text, with the final 0
#define KMC_NUM_MAX       32U                      // a phone number, with the final 0

// Call: what the one call the user should look at is doing
#define KMC_CALL_NONE      0U
#define KMC_CALL_WAIT      1U                      // asked for, not given to the modem yet
#define KMC_CALL_DIALING   2U
#define KMC_CALL_ALERTING  3U                      // it rings at the other side
#define KMC_CALL_ACTIVE    4U
#define KMC_CALL_INCOMING  5U
#define KMC_CALL_HELD      6U
#define KMC_CALL_ENDED     7U
#define KMC_CALL_REFUSED   8U                      // the modem said no; CallCause has its number
#define KMC_CALL_NO_NET    9U                      // not dialled (never given for numbers of 3 digits or less)
#define KMC_CALL_LATE      10U                     // the driver did not get to it in time; not dialled

#define KMC_ACT_DIAL       1U
#define KMC_ACT_ANSWER     2U
#define KMC_ACT_HANGUP     3U
#define KMC_ACT_TONE       4U                      // Num[0] is the key

#define KMC_TX_NONE       0U
#define KMC_TX_SENDING    1U
#define KMC_TX_SENT       2U                       // the network took it
#define KMC_TX_FAILED     3U
#define KMC_TX_UNKNOWN    4U                       // no answer: may or may not have been sent
#define KMC_TX_WAITING    5U                       // the driver has not started on it yet

typedef struct {
  unsigned int  Size;
  unsigned int  Service;                           // 1 = the modem is being served
  unsigned int  Reg4;                              // 1 home, 5 roaming
  unsigned int  Link;                              // 4G data is up
  unsigned int  Signal;                            // best signal + 1, 0 = none
  unsigned int  Sms;                               // 2 = ready, 3 = given up
  unsigned int  Ims;                               // 0 off, 1 not registered, 2 link up, 3 registered
  unsigned int  ImsExt;                            // bit 0 voice, bit 2 SMS
  unsigned int  SmsIn;
  unsigned int  TxId;
  unsigned int  TxResult;
  unsigned int  TxError;
  unsigned int  AgeMs;                             // how old this answer is
  unsigned int  Call;                              // KMC_CALL_xxx
  unsigned int  CallDir;                           // 1 = from outside
  unsigned int  CallN;                             // calls now
  unsigned int  CallReq;                           // Id of the last dial request the driver looked at
  unsigned int  CallSeq;                           // goes up with every change
  unsigned int  CallCause;
  unsigned int  CallReady;                         // incoming call reports are on
  char          CallNum[KMC_NUM_MAX];
} KMC_STATUS;

typedef struct {
  unsigned int  Size;
  unsigned int  Id;                                // never 0
  char          Hex[KMC_HEX_MAX];                  // "00" + the SMS-SUBMIT block
} KMC_SEND;

typedef struct {
  unsigned int  Size;
  unsigned int  Id;                                // never 0
  unsigned int  Act;                               // KMC_ACT_xxx
  char          Num[KMC_NUM_MAX];
} KMC_CALL;

// Emergency numbers in Taiwan (plus 911, which SIM cards and phones know as one). These are never refused, in any state.
static __inline int
KmcIsEcc (const char *N)
{
  static const char  e[4][4] = { "110", "112", "119", "911" };
  int                i;

  for (i = 0; i < 4; i++) {
    if ((N[0] == e[i][0]) && (N[1] == e[i][1]) && (N[2] == e[i][2]) && (N[3] == 0)) {
      return 1;
    }
  }

  return 0;
}

#define IOCTL_KMC_STATUS  CTL_CODE (FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_KMC_SEND    CTL_CODE (FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_KMC_CALL    CTL_CODE (FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#endif
