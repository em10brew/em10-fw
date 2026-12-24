/* A µITRON 4.0 service layer on the open kernel.
 *
 * The camera's own code never calls its kernel directly: it goes through
 * seven wrappers (`OlyQueueWrite/Read`, `OlyEventSet/Wait/Clear`,
 * `OlySemaphoreSignal/Wait`) plus acre_tsk, dly_tsk and ext_tsk — see
 * ../notes/rtos.md.  This is that set of service calls, implemented on
 * FreeRTOS, so the question "could the camera's code run on an open kernel"
 * becomes a question about ABI thunks rather than about semantics.
 *
 * Event flags are implemented here rather than mapped onto FreeRTOS event
 * groups: the camera really does use bit 31 (`od flg all` shows a 0x80000000
 * pattern), and a FreeRTOS event group only carries 24 bits. */
#ifndef ITRON_H
#define ITRON_H

#include <stdint.h>

typedef int ER;
typedef int ID;
typedef int32_t TMO;
typedef uint32_t FLGPTN;
typedef uint32_t ATR;
typedef void (*TASK_FN)(void *);
typedef int BOOL;

/* The system time, as the stock get_tim's packet holds it: two words. */
typedef struct {
	uint32_t ltime;
	uint32_t utime;
} SYSTIM;

#define E_OK        0
#define E_SYS      (-5)
#define E_NOSPT    (-9)
#define E_PAR     (-17)
#define E_ID      (-18)
#define E_CTX     (-25)
#define E_NOMEM   (-33)
#define E_OBJ     (-41)
#define E_QOVR    (-43)
#define E_NOEXS   (-42)
#define E_TMOUT   (-50)
#define E_ILUSE   (-28)

#define TMO_POL     0
#define TMO_FEVR  (-1)

#define TA_TFIFO    0x00
#define TA_TPRI     0x01
#define TA_WSGL     0x00
#define TA_WMUL     0x02
#define TA_CLR      0x04
#define TA_ACT      0x02
#define TA_MPRI     0x02           /* mailbox: queue the messages by priority */
#define TA_INHERIT  0x02           /* mutex: priority inheritance */
#define TA_CEILING  0x03

#define TWF_ANDW    0x00
#define TWF_ORW     0x01

/* µITRON priorities run 1 (highest) to 16 (lowest), the range the camera's
 * kernel takes; they are mapped onto FreeRTOS's inverted scale. */
#define ITRON_MAX_PRI 16

typedef struct {
	ATR tskatr;
	void *exinf;
	TASK_FN task;
	uint16_t itskpri;
	uint16_t pad;
	uint32_t stksz;
	void *stk;
} T_CTSK;

typedef struct {
	ATR flgatr;
	FLGPTN iflgptn;
} T_CFLG;

typedef struct {
	ATR sematr;
	int isemcnt;
	int maxsem;
} T_CSEM;

typedef struct {
	ATR mbfatr;
	uint32_t maxmsz;
	uint32_t mbfsz;
} T_CMBF;

typedef struct {
	ATR dtqatr;
	uint32_t dtqcnt;
	void *dtq;                 /* the kernel places the buffer */
} T_CDTQ;

typedef struct {
	ATR mbxatr;
	uint32_t maxmpri;
	void *mprihd;
} T_CMBX;

typedef struct {
	ATR mtxatr;
	uint32_t ceilpri;
} T_CMTX;

typedef struct {
	ATR mpfatr;
	uint32_t blkcnt;
	uint32_t blksz;
	void *mpf;
	void *mpfmb;
} T_CMPF;

typedef struct {
	ATR mplatr;
	uint32_t mplsz;
	void *mpl;
	void *mplmb;
} T_CMPL;

/* A mailbox passes the messages themselves, linked through a header the
 * sender puts at the front of each one; a TA_MPRI mailbox keeps its queue in
 * priority order and the header carries the priority. */
typedef struct t_msg {
	struct t_msg *msgnext;
} T_MSG;

typedef struct {
	T_MSG msgque;
	uint32_t msgpri;
} T_MSG_PRI;

/* An object id is the camera's: `cpu << 12 | local id`, with bit 15 marking
 * the class-L tasks.  Objects live in a table per core per class, so the id
 * means what it means on the camera, and a task gets the core affinity its
 * id names. */
#define ITRON_CORE(id)  (((id) >> 12) & 7)
#define ITRON_LOCAL(id) ((id) & 0xFFF)
/* The two zeroes the camera's code passes: itself, and the priority it was
 * created with. */
#define TSK_SELF    0
#define TPRI_INI    0

#define ITRON_ID(core, local) ((ID)(((core) << 12) | (local)))

void itron_init(void);

/* cre_* take the id the configuration gives them; acre_* pick a free one on
 * the calling core. */
/* Set just before a cre_tsk to put a name of your own in the task's TCB. */
extern const char *itron_next_name;

ER cre_tsk(ID tskid, const T_CTSK *pk);
ER cre_flg(ID flgid, const T_CFLG *pk);
ER cre_sem(ID semid, const T_CSEM *pk);
ER cre_mbf(ID mbfid, const T_CMBF *pk);

/* The configured maxmsz of a message buffer, which the stock `trcv_mbf` call
 * relies on instead of taking a size (abi/abi.c); 0 if there is no such
 * buffer. */
uint32_t itron_mbf_maxmsz(ID mbfid);

ER cre_dtq(ID dtqid, const T_CDTQ *pk);
ER cre_mbx(ID mbxid, const T_CMBX *pk);
ER cre_mtx(ID mtxid, const T_CMTX *pk);
ER cre_mpf(ID mpfid, const T_CMPF *pk);
ER cre_mpl(ID mplid, const T_CMPL *pk);

ID acre_dtq(const T_CDTQ *pk);
ID acre_mbx(const T_CMBX *pk);
ID acre_mtx(const T_CMTX *pk);
ID acre_mpf(const T_CMPF *pk);
ID acre_mpl(const T_CMPL *pk);

/* Data queues carry one word per item. */
ER tsnd_dtq(ID dtqid, uint32_t data, TMO tmout);
ER snd_dtq(ID dtqid, uint32_t data);
ER psnd_dtq(ID dtqid, uint32_t data);
ER ipsnd_dtq(ID dtqid, uint32_t data);
ER fsnd_dtq(ID dtqid, uint32_t data);      /* forced: drops the oldest */
ER trcv_dtq(ID dtqid, uint32_t *p_data, TMO tmout);
ER rcv_dtq(ID dtqid, uint32_t *p_data);
ER prcv_dtq(ID dtqid, uint32_t *p_data);

/* Mailboxes pass pointers to the caller's own messages. */
ER snd_mbx(ID mbxid, T_MSG *msg);
ER trcv_mbx(ID mbxid, T_MSG **ppk_msg, TMO tmout);
ER rcv_mbx(ID mbxid, T_MSG **ppk_msg);
ER prcv_mbx(ID mbxid, T_MSG **ppk_msg);

ER tloc_mtx(ID mtxid, TMO tmout);
ER loc_mtx(ID mtxid);
ER ploc_mtx(ID mtxid);
ER unl_mtx(ID mtxid);

ER tget_mpf(ID mpfid, void **p_blk, TMO tmout);
ER get_mpf(ID mpfid, void **p_blk);
ER pget_mpf(ID mpfid, void **p_blk);
ER rel_mpf(ID mpfid, void *blk);

ER tget_mpl(ID mplid, uint32_t blksz, void **p_blk, TMO tmout);
ER get_mpl(ID mplid, uint32_t blksz, void **p_blk);
ER pget_mpl(ID mplid, uint32_t blksz, void **p_blk);
ER rel_mpl(ID mplid, void *blk);

ID acre_tsk(const T_CTSK *pk);
ER act_tsk(ID tskid);
ER get_tid(ID *p_tskid);
ER exd_tsk(void);
ER ext_tsk(void);
ER dly_tsk(uint32_t ms);
ER dis_dsp(void);
ER ena_dsp(void);
BOOL sns_dsp(void);
ER del_tsk(ID tskid);
ER sus_tsk(ID tskid);
ER rsm_tsk(ID tskid);
ER wup_tsk(ID tskid);
ER iwup_tsk(ID tskid);
ER slp_tsk(void);
ER tslp_tsk(TMO tmout);
ER get_tim(SYSTIM *p_systim);
ER chg_pri(ID tskid, int tskpri);

ID acre_flg(const T_CFLG *pk);
ER set_flg(ID flgid, FLGPTN setptn);
ER iset_flg(ID flgid, FLGPTN setptn);
ER clr_flg(ID flgid, FLGPTN clrptn);
ER twai_flg(ID flgid, FLGPTN waiptn, uint32_t wfmode, FLGPTN *p_flgptn, TMO tmout);

ID acre_sem(const T_CSEM *pk);
ER del_sem(ID semid);
ER sig_sem(ID semid);
ER isig_sem(ID semid);
ER twai_sem(ID semid, TMO tmout);

ID acre_mbf(const T_CMBF *pk);
ER del_mbf(ID mbfid);
ER tsnd_mbf(ID mbfid, const void *msg, uint32_t msgsz, TMO tmout);
int trcv_mbf(ID mbfid, void *msg, uint32_t maxsz, TMO tmout);

#endif
