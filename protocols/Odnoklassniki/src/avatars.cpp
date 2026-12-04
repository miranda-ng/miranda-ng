/*
Copyright (C) 2026 Miranda NG team

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation version 2
of the License.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include "stdafx.h"

bool COdnoklassnikiProto::GetDbAvatarInfo(PROTO_AVATAR_INFORMATION &pai)
{
	ptrA uid(getStringA(pai.hContact, DB_KEY_ID));
	if (uid == NULL)
		return false;

	CMStringW wszPath(GetAvatarPath());
	wszPath.AppendFormat(L"\\%S.jpg", uid.get());

	wcsncpy_s(pai.filename, wszPath, _TRUNCATE);
	pai.format = PA_FORMAT_JPEG;
	return true;
}

INT_PTR COdnoklassnikiProto::GetAvatarInfo(WPARAM wParam, LPARAM lParam)
{
	if (!lParam)
		return GAIR_NOAVATAR;

	PROTO_AVATAR_INFORMATION *pai = (PROTO_AVATAR_INFORMATION *)lParam;
	ptrA szAvatar(getStringA(pai->hContact, "Avatar"));
	if (!szAvatar || !GetDbAvatarInfo(*pai))
		return GAIR_NOAVATAR;

	bool fileExist = _waccess(pai->filename, 0) == 0;

	bool needLoad;
	if (pai->hContact)
		needLoad = (wParam & GAIF_FORCE) && (!fileExist || db_get_b(pai->hContact, "ContactPhoto", "NeedUpdate", 0));
	else
		needLoad = (wParam & GAIF_FORCE) || !fileExist;

	if (needLoad) {
		MHttpRequest req(REQUEST_GET);
		req.flags = NLHRF_HTTP11 | NLHRF_SSL | NLHRF_REDIRECT | NLHRF_NOUSERAGENT;
		req.m_szUrl = szAvatar;
		req.AddHeader("User-Agent", OK_USER_AGENT);

		NLHR_PTR reply(Netlib_DownloadFile(m_hNetlibUser, &req, pai->filename));
		fileExist = (reply && reply->resultCode == 200);
	}

	return (fileExist) ? GAIR_SUCCESS : GAIR_NOAVATAR;
}

INT_PTR COdnoklassnikiProto::GetAvatarCaps(WPARAM wParam, LPARAM lParam)
{
	switch (wParam) {
	case AF_MAXSIZE:
		{
			POINT *size = (POINT *)lParam;
			if (size) {
				size->x = 128;
				size->y = 128;
			}
		}
		break;

	case AF_PROPORTION:
		return PIP_SQUARE;

	case AF_FORMATSUPPORTED:
		return lParam == PA_FORMAT_JPEG;

	case AF_ENABLED:
		return 1;

	case AF_DELAYAFTERFAIL:
		// request avatar again in one hour if server gave an error
		return 60 * 60 * 1000;

	case AF_FETCHIFPROTONOTVISIBLE:
	case AF_FETCHIFCONTACTOFFLINE:
		// avatars can be fetched all the time (server only operation)
		return 1;
	}

	return 0;
}

INT_PTR COdnoklassnikiProto::GetMyAvatar(WPARAM wParam, LPARAM lParam)
{
	if (!wParam || !lParam)
		return -3;

	wchar_t *buf = (wchar_t *)wParam;
	int  size = (int)lParam;

	PROTO_AVATAR_INFORMATION ai = { 0 };
	switch (GetAvatarInfo(0, (LPARAM)&ai)) {
	case GAIR_SUCCESS:
		wcsncpy(buf, ai.filename, size);
		buf[size - 1] = 0;
		return 0;

	case GAIR_WAITFOR:
		return -1;

	default:
		return -2;
	}
}
