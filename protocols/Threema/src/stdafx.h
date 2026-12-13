/*
Copyright © 2026 Miranda NG team

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.

AI-assisted (Claude, Anthropic).

Threema protocol for Miranda NG based on libthreema (Threema Desktop 2.0).

Note: the plugin links the Rust bridge (bridge/, AGPL-3.0-only), which is based on libthreema
(Threema GmbH, AGPL-3.0-only). The resulting Threema.dll as a whole is therefore distributed under
the terms of the GNU AGPL v3 (combination permitted by section 13 of GPLv3 and AGPLv3; this
plugin's own code is GPL-2.0-or-later and may thus be used under GPLv3).
*/

#pragma once

#include <windows.h>
#include <malloc.h>
#include <time.h>

#include <sys/stat.h>

#include <memory>
#include <vector>

#include <newpluginapi.h>

#include <m_protoint.h>
#include <m_protosvc.h>

#include <m_clist.h>
#include <m_contacts.h>
#include <m_database.h>
#include <m_gui.h>
#include <m_icolib.h>
#include <m_ignore.h>
#include <m_json.h>
#include <m_langpack.h>
#include <m_message.h>
#include <m_netlib.h>
#include <m_options.h>
#include <m_protocols.h>
#include <m_skin.h>

#include "../../libs/libqrencode/src/qrencode.h"
#include "../bridge/include/threema_bridge.h"

#define MODULENAME "Threema"

#include "version.h"
#include "resource.h"
#include "proto.h"

struct CMPlugin : public ACCPROTOPLUGIN<CThreemaProto>
{
	CMPlugin();

	int Load() override;
};
