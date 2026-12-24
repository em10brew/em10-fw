/* Exercises the µITRON layer the way the camera's own code uses it: an event
 * flag released by another task (including bit 31, which a FreeRTOS event
 * group could not carry), a polled wait on a cleared flag, an AND wait, a
 * variable-length message buffer, a counting semaphore to exhaustion, a
 * task created at run time, and one round of every other class the camera's
 * kernel offers: data queues, mailboxes, mutexes and both kinds of memory
 * pool.  Prints a line per check. */
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>
#include "itron.h"
#include "board.h"

static int pass, fail;
static ID F, G, S, M;

static void check(const char *what, int ok)
{
	kputs(ok ? "  pass  " : "  FAIL  ");
	kputs(what);
	kputc('\n');
	if (ok) pass++; else fail++;
}

static void helper(void *exinf)
{
	check("acre_tsk exinf reaches the task", exinf == (void *)0x1234);
	dly_tsk(10); set_flg(F, 0x80000000u);
	dly_tsk(10); tsnd_mbf(M, "hello", 5, TMO_FEVR);
	dly_tsk(10); sig_sem(S); sig_sem(S);
	dly_tsk(10); set_flg(G, 1);
	dly_tsk(10); set_flg(G, 2);
	ext_tsk();
}

void itron_selftest(void)
{
	FLGPTN p = 0;
	char buf[16];
	int n;

	kputs("\nitron: self-test\n");

	T_CFLG cflg = { TA_TFIFO | TA_WSGL | TA_CLR, 0 };   /* the camera's own attribute */
	F = acre_flg(&cflg);
	G = acre_flg(&cflg);
	T_CSEM csem = { TA_TFIFO, 0, 4 };
	S = acre_sem(&csem);
	T_CMBF cmbf = { TA_TFIFO, 64, 256 };
	M = acre_mbf(&cmbf);
	check("acre_flg / acre_sem / acre_mbf", F > 0 && G > 0 && S > 0 && M > 0);

	T_CTSK ctsk = { TA_ACT, (void *)0x1234, helper, 12, 0, 0x400, NULL };
	ID h = acre_tsk(&ctsk);
	check("acre_tsk", h > 0);
	check("acre_tsk rejects priority 0", acre_tsk(&(T_CTSK){ TA_ACT, NULL, helper, 0, 0, 0x400, NULL }) == E_PAR);

	check("twai_flg OR on bit 31", twai_flg(F, 0x80000000u, TWF_ORW, &p, TMO_FEVR) == E_OK && p == 0x80000000u);
	check("TA_CLR cleared the pattern", twai_flg(F, 0x80000000u, TWF_ORW, &p, TMO_POL) == E_TMOUT);

	n = trcv_mbf(M, buf, sizeof buf, TMO_FEVR);
	check("trcv_mbf keeps the message length", n == 5 && !memcmp(buf, "hello", 5));

	check("twai_sem 1", twai_sem(S, TMO_FEVR) == E_OK);
	check("twai_sem 2", twai_sem(S, TMO_FEVR) == E_OK);
	check("twai_sem times out when empty", twai_sem(S, 50) == E_TMOUT);

	check("twai_flg AND over two setters", twai_flg(G, 3, TWF_ANDW, &p, TMO_FEVR) == E_OK && p == 3);

	/* ---- the classes the camera's drivers use besides those ---- */

	{	/* a data queue: one word per item, and full means full */
		ID D = acre_dtq(&(T_CDTQ){ TA_TFIFO, 2, NULL });
		uint32_t v = 0;
		check("acre_dtq", D > 0);
		check("psnd_dtq / prcv_dtq",
		      psnd_dtq(D, 0xC0FFEE) == E_OK && psnd_dtq(D, 2) == E_OK &&
		      psnd_dtq(D, 3) == E_TMOUT &&
		      prcv_dtq(D, &v) == E_OK && v == 0xC0FFEE);
		check("fsnd_dtq drops the oldest",
		      psnd_dtq(D, 10) == E_OK && fsnd_dtq(D, 11) == E_OK &&
		      prcv_dtq(D, &v) == E_OK && v == 10 &&
		      prcv_dtq(D, &v) == E_OK && v == 11 &&
		      prcv_dtq(D, &v) == E_TMOUT);
	}

	{	/* a mailbox: the messages are the queue, and TA_MPRI orders them */
		static T_MSG_PRI m1, m2, m3;
		ID B = acre_mbx(&(T_CMBX){ TA_TFIFO | TA_MPRI, 8, NULL });
		T_MSG *got = NULL;
		m1.msgpri = 3; m2.msgpri = 1; m3.msgpri = 2;
		check("acre_mbx", B > 0);
		check("snd_mbx / prcv_mbx by priority",
		      snd_mbx(B, (T_MSG *)&m1) == E_OK &&
		      snd_mbx(B, (T_MSG *)&m2) == E_OK &&
		      snd_mbx(B, (T_MSG *)&m3) == E_OK &&
		      prcv_mbx(B, &got) == E_OK && got == (T_MSG *)&m2 &&
		      prcv_mbx(B, &got) == E_OK && got == (T_MSG *)&m3 &&
		      prcv_mbx(B, &got) == E_OK && got == (T_MSG *)&m1 &&
		      prcv_mbx(B, &got) == E_TMOUT);
	}

	{	/* a mutex, and the ceiling attribute refused rather than faked */
		ID X = acre_mtx(&(T_CMTX){ TA_INHERIT, 0 });
		check("acre_mtx", X > 0);
		check("loc_mtx / unl_mtx",
		      ploc_mtx(X) == E_OK && unl_mtx(X) == E_OK);
		check("acre_mtx refuses TA_CEILING",
		      acre_mtx(&(T_CMTX){ TA_CEILING, 4 }) == E_NOSPT);
	}

	{	/* a fixed-size pool: four blocks, and the fifth has to wait */
		ID P = acre_mpf(&(T_CMPF){ TA_TFIFO, 4, 64, NULL, NULL });
		void *b[5] = { 0 };
		int got = 1;
		check("acre_mpf", P > 0);
		for (int k = 0; k < 4; k++)
			if (pget_mpf(P, &b[k]) != E_OK || !b[k]) got = 0;
		check("pget_mpf handed out every block", got);
		check("the pool is empty then", pget_mpf(P, &b[4]) == E_TMOUT);
		check("rel_mpf gives one back",
		      rel_mpf(P, b[0]) == E_OK && pget_mpf(P, &b[4]) == E_OK &&
		      b[4] == b[0]);
		check("rel_mpf refuses a block that is not the pool's",
		      rel_mpf(P, buf) == E_PAR);
	}

	{	/* a variable-size pool, against its own byte budget */
		ID L = acre_mpl(&(T_CMPL){ TA_TFIFO, 256, NULL, NULL });
		void *a = NULL, *b = NULL;
		check("acre_mpl", L > 0);
		check("pget_mpl within the budget",
		      pget_mpl(L, 100, &a) == E_OK && a != NULL);
		check("pget_mpl past the budget",
		      pget_mpl(L, 100, &b) == E_OK && pget_mpl(L, 100, &b) == E_TMOUT);
		check("rel_mpl gives the budget back",
		      rel_mpl(L, a) == E_OK && pget_mpl(L, 100, &a) == E_OK);
	}

	check("E_NOEXS for an id that does not exist", set_flg(9999, 1) == E_NOEXS);
	check("E_PAR for an empty wait pattern", twai_flg(F, 0, TWF_ORW, &p, TMO_POL) == E_PAR);

	kputs("itron: ");
	kputu((uint32_t)pass);
	kputs(" passed, ");
	kputu((uint32_t)fail);
	kputs(" failed\n\n");
}
