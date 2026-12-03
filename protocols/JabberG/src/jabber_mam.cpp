/*

Jabber Protocol Plugin for Miranda NG

Copyright (c) 2002-04 Santithorn Bunchua
Copyright (c) 2005-12 George Hazan
Copyright (c) 2007    Maxim Mluhov
Copyright (C) 2012-26 Miranda NG team

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#include "stdafx.h"
#include "jabber_iq.h"
#include "jabber_caps.h"

/////////////////////////////////////////////////////////////////////////////////////////
// Paged retrieval
//
// A dataset larger than one page is complete only if the client asks for the rest. The server
// answers with <iq type='result'><fin complete='false'/></iq> and stops talking; the messages it
// did select keep arriving as <message> stanzas, and nothing in that stream can tell "that's all"
// apart from "that's one page". The decision belongs to whoever reads <fin> -- until now nobody
// did, the catch-up query was sent as a bare <iq> with no response handler registered at all, so
// every archive bigger than a page was silently truncated at the first one.

#define MAM_CHAIN_SKIP  0   // move the live cursor, one stanza is enough
#define MAM_CHAIN_LIVE  1   // incremental catch-up after login
#define MAM_CHAIN_HIST  2   // "Load history" of a single contact

// Belt and braces for a server that keeps answering complete='false' with the same cursor. At
// 1000 stanzas a page this caps one login at 50k archived messages, which is far past any archive
// we expect to walk through at once.
#define MAM_MAX_PAGES  50

struct MamChain
{
	int       nKind;
	int       nPages;       // requests sent so far, this chain included
	CMStringA szAfter;      // RSM cursor the request in flight was built with
	CMStringA szWith;       // 'with' filter, history chains only
};

static const char* MamChainName(int nKind)
{
	switch (nKind) {
	case MAM_CHAIN_LIVE: return "catch-up";
	case MAM_CHAIN_HIST: return "history";
	default:             return "cursor";
	}
}

// Sends one page of a retrieval. The chain becomes the IQ's user data and stays alive until the
// handler below ends the chain, which it also does when the request errors out or expires -- the
// IQ manager calls the handler in all three cases.
static void MamSendPage(CJabberProto *pro, MamChain *chain)
{
	CJabberIqInfo *pReq = pro->AddIQ(&CJabberProto::OnIqMamFin, JABBER_IQ_TYPE_SET, nullptr, chain);
	// no params to parse: the handler reads <fin> from the node itself and every piece of state it
	// needs is in the chain. The history loader used to ask for the contact of the response's `from`
	// and then read a JID out of it, which yields nothing at all when the server -- as it may, the
	// request went to the server and not to a contact -- answers with no `from`.

	XmlNodeIq iq(pReq);
	if (pro->m_szMamArchiveJid[0] != '\0')
		// XEP-0313 3.4: a retrieval is addressed to the archive, not to whoever happens to own the
		// stream. Disco named the JID that advertised the feature (OnIqResultServerDiscoInfo), so it
		// gets asked by name. With nothing discovered an addressless IQ is all there is left to send,
		// and the server routes it wherever it likes -- which is what used to happen always.
		iq << XATTR("to", pro->m_szMamArchiveJid);

	auto *query = iq << XCHILDNS("query", JABBER_FEAT_MAM);
	query << XATTR("queryid",
		(chain->nKind == MAM_CHAIN_LIVE) ? MAM_QUERY_LIVE :
		(chain->nKind == MAM_CHAIN_HIST) ? MAM_QUERY_HIST : MAM_QUERY_SKIP);

	if (chain->nKind != MAM_CHAIN_LIVE) {
		// The live catch-up asks for everything newer than the cursor and filters nothing; the
		// other two bound the result set by time or by peer. `start` stays unused on purpose -- no
		// option in this plugin asks for a lower time bound, and a made-up one would silently hide
		// archived traffic. `before-id`/`after-id` are the urn:xmpp:mam:2#extended spelling of what
		// the <set> below already does with RSM, which every server that serves MAM has to speak.
		auto *form = query << XCHILDNS("x", JABBER_FEAT_DATA_FORMS) << XATTR("type", "submit");
		form << XCHILD("field") << XATTR("var", "FORM_TYPE") << XATTR("type", "hidden") << XCHILD("value", JABBER_FEAT_MAM);
		if (chain->nKind == MAM_CHAIN_SKIP) {
			char buf[100];
			time2str(time(0), buf, _countof(buf));
			form << XCHILD("field") << XATTR("var", "end") << XCHILD("value", buf);
		}
		else if (!chain->szWith.IsEmpty())
			form << XCHILD("field") << XATTR("var", "with") << XCHILD("value", chain->szWith);
	}

	auto *set = query << XCHILDNS("set", JABBER_FEAT_RSM);
	if (chain->nKind == MAM_CHAIN_SKIP) {
		// An empty <before/> is XEP-0059's "the last page": a single stanza, the newest one, which
		// is exactly what moving a cursor needs. Without a window the server returns the *first*
		// page instead, and the cursor used to land on the Nth-oldest archived stanza -- the next
		// login then took that for `after=` and walked the archive from the beginning of time.
		set << XCHILD("max", "1");
		set << XCHILD("before");
	}
	else {
		set << XCHILD("max", "1000");
		if (!chain->szAfter.IsEmpty())
			set << XCHILD("after", chain->szAfter);
	}

	pro->m_ThreadInfo->send(iq);
}

void CJabberProto::OnIqResultMamInfo(const TiXmlElement *iqNode, CJabberIqInfo *pInfo)
{
	if (pInfo->GetIqType() == JABBER_IQ_TYPE_RESULT) {
		if (auto *n = XmlFirstChild(iqNode, "prefs")) {
			m_bMamPrefsAvailable = true;

			if (auto *type = n->Attribute("default")) {
				if (!strcmp(type, "never"))
					m_iMamMode = 0;
				else if (!strcmp(type, "roster"))
					m_iMamMode = 1;
				else
					m_iMamMode = 2;
			}
		}
	}

	// Shall we retrieve missing messages? Only for the request that asked for it (jabber_iqid.cpp
	// tags that one with the instance pointer), and only while the server is actually archiving:
	// with default='never' the query is guaranteed to come back empty, and the log would then tell
	// the user the archive has nothing when nothing was ever asked to be stored. Live traffic from
	// the <always/> list still arrives normally and still moves the cursor.
	if (pInfo->GetUserData() != nullptr && m_iMamMode != 0)
		MamRetrieveMissingMessages();
}

// XEP-0313 replaces the whole preference record on a set: a <prefs> without lists doesn't mean
// "leave the lists alone", it means "the lists are empty now" -- Prosody rebuilds the record from
// the element it was given and stores nothing for a list it didn't find. The old code sent an
// empty <always/> and an empty <never/> by hand, so touching the MAM combobox in our options
// wiped the per-contact lists another client had set. We have no UI for those lists, so the only
// honest set left is: read the record, change the one attribute we own, put the rest back.
void CJabberProto::MamSetMode(int iNewMode)
{
	if (!m_bEnableMam)
		return;

	// the mode rides along as user data, +1 so that 'never' (0) isn't a null pointer
	CJabberIqInfo *pReq = AddIQ(&CJabberProto::OnIqMamPrefsPatch, JABBER_IQ_TYPE_GET, nullptr,
		(void *)(INT_PTR)(iNewMode + 1));
	m_ThreadInfo->send(XmlNodeIq(pReq) << XCHILDNS("prefs", JABBER_FEAT_MAM));
}

// Copies one <always>/<never> list over, jid by jid. An absent or empty source list produces no
// element at all -- the record is being rewritten, and a list we didn't see is one we shouldn't claim.
static void MamCopyPrefsList(TiXmlElement *prefs, const TiXmlElement *prefsOld, const char *szListName)
{
	if (prefsOld == nullptr)
		return;

	TiXmlElement *dst = nullptr;
	for (auto *jid : TiXmlFilter(XmlFirstChild(prefsOld, szListName), "jid")) {
		const char *szJid = jid->GetText();
		if (szJid == nullptr)
			continue;

		if (dst == nullptr)
			dst = XmlAddChildA(prefs, szListName, nullptr);
		XmlAddChildA(dst, "jid", szJid);
	}
}

void CJabberProto::OnIqMamPrefsPatch(const TiXmlElement *iqNode, CJabberIqInfo *pInfo)
{
	int nNewMode = (int)(INT_PTR)pInfo->GetUserData() - 1;
	if (nNewMode < 0 || nNewMode > 2)
		return;

	const TiXmlElement *prefsOld = nullptr;
	if (iqNode != nullptr && pInfo->GetIqType() == JABBER_IQ_TYPE_RESULT)
		prefsOld = XmlFirstChild(iqNode, "prefs");
	else
		debugLogA("MAM: the archive preferences couldn't be read, setting the default on its own "
			"will leave the per-contact lists of other clients empty");

	const char *szMode = (nNewMode == 0) ? "never" : (nNewMode == 1) ? "roster" : "always";

	// a missing `default` is not "unchanged" either -- Prosody reads it as 'always', so it goes in
	// every time. The response is the same handler the login used, which keeps m_iMamMode in step
	// with whatever the server agrees to.
	XmlNodeIq iq(AddIQ(&CJabberProto::OnIqResultMamInfo, JABBER_IQ_TYPE_SET));
	auto *prefs = iq << XCHILDNS("prefs", JABBER_FEAT_MAM) << XATTR("default", szMode);
	MamCopyPrefsList(prefs, prefsOld, "always");
	MamCopyPrefsList(prefs, prefsOld, "never");
	m_ThreadInfo->send(iq);
}

/////////////////////////////////////////////////////////////////////////////////////////

void CJabberProto::MamRetrieveMissingMessages()
{
	// XEP-0313 7. wants the archive to announce itself at the user's bare JID. Disco found no such
	// thing, so this retrieval is an addressless request the server may answer or drop, and a dropped
	// one looks exactly like an empty archive from here. One line in the log is the difference
	// between "the server has nothing" and "nobody ever asked it".
	if (!m_bMamArchiveFound)
		debugLogA("MAM: no archive was discovered at %s, leaving the retrieval for the server to route",
			m_szJabberJID);

	CMStringA szLastId = getMStringA("LastMamId:live");
	if (szLastId.IsEmpty()) {
		// The cursor used to be a single account-wide key that a per-contact history download
		// also wrote to (B3), so it could be left pointing at a years-old stanza. Adopt its
		// value once rather than treat the account as fresh and re-fetch everything; the old
		// key stays in the database so an older build still finds its cursor.
		szLastId = getMStringA("LastMamId");
		if (!szLastId.IsEmpty())
			setString("LastMamId:live", szLastId);
	}

	m_nMamCaughtUp = 0;

	MamChain *chain = new MamChain();
	chain->nPages = 1;
	if (szLastId.IsEmpty())
		// in this query we need to receive message ids only
		chain->nKind = MAM_CHAIN_SKIP;
	else {
		chain->nKind = MAM_CHAIN_LIVE;
		chain->szAfter = szLastId;
	}
	MamSendPage(this, chain);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Contact's history loader

void CJabberProto::MamSendForm(const char *pszWith, const char *pszAfter)
{
	MamChain *chain = new MamChain();
	chain->nKind = MAM_CHAIN_HIST;
	chain->nPages = 1;
	if (pszWith != nullptr)
		chain->szWith = pszWith;
	if (pszAfter != nullptr)
		chain->szAfter = pszAfter;
	MamSendPage(this, chain);
}

// Is this iq an <error> whose stanza condition is item-not-found? XEP-0313 4.1.3 makes that answer
// mandatory for a page request naming an archive id the archive doesn't hold -- retention deleted
// the stanza, the store was restored from a backup, the server was rebuilt.
static bool MamIqErrorItemNotFound(const TiXmlElement *iqNode)
{
	const TiXmlElement *error = (iqNode != nullptr) ? XmlFirstChild(iqNode, "error") : nullptr;
	return error != nullptr && XmlFirstChild(error, "item-not-found") != nullptr;
}

void CJabberProto::OnIqMamFin(const TiXmlElement *iqNode, CJabberIqInfo *pInfo)
{
	MamChain *chain = (MamChain *)pInfo->GetUserData();
	if (chain == nullptr)
		return;

	// A cursor the archive has never heard of ends the chain in a way that repeats: the id stays in
	// the database, so the next login asks for it again and fails again, and the account stops
	// catching up for good. Both cursors go to the waste bin with it and the query is asked once
	// more without an id -- which, having no id in it, cannot fail this way a second time.
	if (chain->nPages == 1 && !chain->szAfter.IsEmpty() && MamIqErrorItemNotFound(iqNode)) {
		CMStringA szDropped = chain->szAfter;
		debugLogA("MAM: the %s query named an archive id the server doesn't know (%s), the cursor is being dropped",
			MamChainName(chain->nKind), (const char*)szDropped);

		if (chain->nKind == MAM_CHAIN_LIVE) {
			// start over the way a fresh account does: one stanza to move the cursor by, no replay
			delSetting("LastMamId:live");
			chain->nKind = MAM_CHAIN_SKIP;
		}
		else if (chain->nKind == MAM_CHAIN_HIST && !chain->szWith.IsEmpty()) {
			// the `with` filter still stands, the download only begins at the archive's start again
			char szPeer[JABBER_MAX_JID_LEN];
			JabberStripJid(chain->szWith, szPeer, _countof(szPeer));
			CMStringA szCursorName;
			szCursorName.Format("LastMamId:%s", szPeer);
			delSetting(szCursorName);
		}

		chain->szAfter.Empty();
		MamSendPage(this, chain);   // the chain belongs to the new request now
		return;
	}

	// <fin> closes the query and is the only statement about whether anything is left: a short page
	// means nothing, XEP-0059 forbids reading the end of a result set into a short response. A
	// missing <fin>, an <error> or an expired request (a null node, which the IQ manager hands to
	// every handler of a request it gives up on) all end the chain too.
	const TiXmlElement *fin = (iqNode != nullptr) ? XmlGetChildByTag(iqNode, "fin", "xmlns", JABBER_FEAT_MAM) : nullptr;
	bool bComplete = fin != nullptr && !mir_strcmp(XmlGetAttr(fin, "complete"), "true");

	CMStringA szLast;
	if (fin != nullptr)
		if (auto *set = XmlGetChildByTag(fin, "set", "xmlns", JABBER_FEAT_RSM))
			if (auto *last = XmlGetChildText(set, "last"))
				szLast = last;

	// The cursor probe wants one stanza to remember, not the archive behind it, so it never pages.
	if (fin != nullptr && !bComplete && chain->nKind != MAM_CHAIN_SKIP && !szLast.IsEmpty() &&
		mir_strcmp(szLast, chain->szAfter) != 0 && chain->nPages < MAM_MAX_PAGES)
	{
		chain->szAfter = szLast;
		chain->nPages++;
		MamSendPage(this, chain);   // the chain belongs to the new request now
		return;
	}

	if (chain->nKind == MAM_CHAIN_LIVE)
		// the one number that says whether catching up worked at all
		debugLogA("MAM: catch-up ended after %d page(s), %d archived message(s) received",
			chain->nPages, m_nMamCaughtUp);

	if (iqNode == nullptr)
		debugLogA("MAM: %s query expired after %d page(s)", MamChainName(chain->nKind), chain->nPages);
	else if (pInfo->GetIqType() != JABBER_IQ_TYPE_RESULT)
		debugLogA("MAM: %s query failed on page %d", MamChainName(chain->nKind), chain->nPages);
	else if (fin == nullptr)
		debugLogA("MAM: %s query answered with no <fin>, %d page(s)", MamChainName(chain->nKind), chain->nPages);
	else if (!bComplete)
		debugLogA("MAM: %s query stopped at page %d with the result set still incomplete",
			MamChainName(chain->nKind), chain->nPages);

	delete chain;
}

INT_PTR __cdecl CJabberProto::OnMenuLoadHistory(WPARAM hContact, LPARAM)
{
	if (hContact == 0 || !m_bEnableMam || !m_bJabberOnline)
		return 0;

	// Loading merges, it no longer replaces. Every archived stanza is looked up in the local
	// database by its archive id before it is inserted (MessageHandleMam), so asking again for a
	// conversation the database already holds adds nothing. The request used to begin by deleting
	// every event of the contact on a Yes/No/Cancel prompt, which destroyed local copies of
	// messages the server never archived -- and it did that on an answer of 'No' too, the test
	// being `IDYES ==` with both No and Cancel falling through into the load below. Erasing is a
	// menu entry of its own now, so it can be read as what it is.
	ptrA jid(getUStringA(hContact, "jid"));
	if (jid == nullptr)
		return 0;

	// Resume where the download of this contact stopped instead of walking the archive from the
	// beginning of time on every click. MessageHandleMam leaves LastMamId:<peer> pointing at the
	// newest archive id it stored for that peer, so asking for whatever comes after it turns the
	// second click into "the messages that arrived since the first one", and the merge makes
	// whatever still overlaps free. No cursor means nothing to resume from: a first load has to
	// start at the beginning of the archive, which is what an empty `after` does.
	char szPeer[JABBER_MAX_JID_LEN];
	JabberStripJid(jid, szPeer, _countof(szPeer));
	CMStringA szCursorName;
	szCursorName.Format("LastMamId:%s", szPeer);
	MamSendForm(jid, getMStringA(szCursorName));
	return 0;
}

INT_PTR __cdecl CJabberProto::OnMenuEraseAndLoadHistory(WPARAM hContact, LPARAM)
{
	if (hContact == 0 || !m_bEnableMam || !m_bJabberOnline)
		return 0;

	// The only place in the plugin that throws user data away: it states the loss, offers two
	// answers, and leaves the safe one highlighted. What it is for is a history an older build
	// damaged -- archived messages were written under the stanza id and looked up under the
	// archive id, so each reload appended a second copy of the conversation, and no dedup can
	// pair those rows afterwards because they were stored under different ids.
	if (MessageBoxW(nullptr, TranslateT("Local history of this contact will be deleted and loaded from the server again.\n\nMessages that were never archived will be lost, the server cannot return them."), m_tszUserName, MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK)
		return 0;

	DB::ECPTR pCursor(DB::Events(hContact));
	while (pCursor.FetchNext())
		pCursor.DeleteEvent();

	// The cursor has to go with the rows it describes: the reload below resumes from
	// LastMamId:<peer>, and a cursor that outlives the local copy of the conversation would ask the
	// archive for what comes after the newest stanza we ever had -- nothing, for a contact nobody
	// wrote to since. The account-wide live cursor is a different matter and stays.
	ptrA jid(getUStringA(hContact, "jid"));
	if (jid != nullptr) {
		char szPeer[JABBER_MAX_JID_LEN];
		JabberStripJid(jid, szPeer, _countof(szPeer));
		CMStringA szCursorName;
		szCursorName.Format("LastMamId:%s", szPeer);
		delSetting(szCursorName);
	}

	return OnMenuLoadHistory(hContact, 0);
}
