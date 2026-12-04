// Ground forces share playercollide's verified client addresses and hook helpers.
// The displacement is added to stock movement before its world collision step.
struct GroundForce
{
    unsigned __int64 player = 0;
    unsigned map = 0;
    DWORD expires = 0;
    float x = 0, y = 0, z = 0, speed = 0;
    bool radial = false;
};

static GroundForce g_groundForces[2];
static bool g_groundForceInstalled = false;
static DWORD g_groundForceLastReport = 0;
static unsigned __int64 g_groundForceReportPlayer = 0;
static unsigned g_groundForceReportMap = 0;
static unsigned const* const kGroundForceMap = (unsigned const*)0x00ADFBC4;

using GroundDeltaFn = int (__thiscall*)(void*, DWORD, float*);
using GroundIntegrateFn = int (__thiscall*)(void*, DWORD, DWORD, const float*);
using GroundHeartbeatFn = void (__thiscall*)(void*, DWORD, DWORD, float, DWORD, DWORD, DWORD, DWORD);
static GroundDeltaFn const pGroundDelta = (GroundDeltaFn)0x00987D00;
static GroundIntegrateFn const pGroundIntegrate = (GroundIntegrateFn)0x006E9E20;
static GroundHeartbeatFn const pGroundHeartbeat = (GroundHeartbeatFn)0x0071F0C0;

static void* GroundForcePlayer(void* movement, unsigned __int64 guid)
{
    void* player = guid ? pObjectPtr(DWORD(guid), DWORD(guid >> 32), kTypeMaskUnitOrPlayer) : nullptr;
    return player && movement == (BYTE*)player + kOff_Movement ? player : nullptr;
}

static bool GroundForceDelta(void* movement, DWORD now, DWORD stepMs, unsigned __int64 guid, float& dx, float& dy)
{
    if (!stepMs || !GroundForcePlayer(movement, guid))
        return false;

    BYTE const* mv = (BYTE const*)movement;
    // Transport, gravity disabled, root, falling, swimming, or flying.
    if ((*(DWORD const*)(mv + 0x44) & 0x02203E00) || *(void* const*)(mv + 0xBC))
        return false;

    float const* pos = (float const*)(mv + kOff_CMovementPos);
    float strongest = 0.0f;
    for (GroundForce const& force : g_groundForces) {
        LONG const left = LONG(force.expires - now);
        if (force.player != guid || force.map != *kGroundForceMap || left <= 0 || force.speed <= strongest)
            continue;

        float vx = force.x, vy = force.y;
        float distance = 0.0f;
        if (force.radial) {
            vx -= pos[0];
            vy -= pos[1];
            float const dz = force.z - pos[2];
            float const distanceSquared = vx * vx + vy * vy;
            if (distanceSquared <= 0.25f || distanceSquared + dz * dz > 144.0f)
                continue;
            distance = sqrtf(distanceSquared);
            vx /= distance;
            vy /= distance;
        }

        DWORD const frame = stepMs < 100 ? stepMs : 100;
        float step = force.speed * (frame < DWORD(left) ? frame : DWORD(left)) * 0.001f;
        if (force.radial && step > distance - 0.5f)
            step = distance - 0.5f;
        dx = vx * step;
        dy = vy * step;
        strongest = force.speed;
    }
    return strongest > 0.0f;
}

static bool GroundForceAny(DWORD now)
{
    return g_groundForceInstalled &&
        ((g_groundForces[0].player && LONG(g_groundForces[0].expires - now) > 0) ||
         (g_groundForces[1].player && LONG(g_groundForces[1].expires - now) > 0));
}

static int __cdecl GroundForceMoving(void* movement, DWORD time, float* delta, DWORD stepMs)
{
    int const moving = pGroundDelta(movement, time, delta);
    DWORD const now = GetTickCount();
    float dx, dy;
    if (!GroundForceAny(now) || !GroundForceDelta(movement, now, stepMs, pGetActiveGuid(), dx, dy))
        return moving;
    if (!moving)
        delta[0] = delta[1] = delta[2] = 0.0f;
    delta[0] += dx;
    delta[1] += dy;
    return 1;
}

// The stock call has (time, delta) on the stack and the substep length in EDI.
__declspec(naked) static void GroundForceMovingStub()
{
    __asm {
        push edi
        push dword ptr [esp + 12]
        push dword ptr [esp + 12]
        push ecx
        call GroundForceMoving
        add esp, 16
        ret 8
    }
}

static void __cdecl GroundForceIdle(void* movement, DWORD time, DWORD stepMs)
{
    DWORD const now = GetTickCount();
    bool const forceActive = GroundForceAny(now);
    if (!forceActive && !g_groundForceReportPlayer)
        return;
    unsigned __int64 const guid = pGetActiveGuid();
    void* player = GroundForcePlayer(movement, guid);
    if (!player)
        return;

    float delta[3] = {};
    bool const pushing = forceActive && GroundForceDelta(movement, now, stepMs, guid, delta[0], delta[1]);
    if (pushing) {
        float const* pos = (float const*)((BYTE*)movement + kOff_CMovementPos);
        float const x = pos[0], y = pos[1];
        // Stock skips the swept integration for a stationary mover. Run the
        // same step here with only the force vector, then report through the
        // native heartbeat sender while the player is being moved.
        pGroundIntegrate(movement, time, stepMs, delta);
        if (pos[0] != x || pos[1] != y) {
            g_groundForceReportPlayer = guid;
            g_groundForceReportMap = *kGroundForceMap;
        }
    }

    if (g_groundForceReportPlayer == guid && g_groundForceReportMap == *kGroundForceMap &&
        (!pushing || now - g_groundForceLastReport >= 120)) {
        pGroundHeartbeat(player, time, 0xEE, 0.0f, 0, 0, 0, 0xFF);
        g_groundForceLastReport = now;
        g_groundForceReportPlayer = 0;
    } else if (g_groundForceReportPlayer != guid || g_groundForceReportMap != *kGroundForceMap) {
        g_groundForceReportPlayer = 0;
    }
}

static DWORD const kGroundIdleMoving = 0x006F0AD9;
static DWORD const kGroundIdleDone = 0x006F0B52;
__declspec(naked) static void GroundForceIdleStub()
{
    __asm {
        test eax, 40C010FFh
        jnz moving
        pushfd
        pushad
        push esi
        push ebx
        push edi
        call GroundForceIdle
        add esp, 12
        popad
        popfd
        jmp dword ptr [kGroundIdleDone]
    moving:
        jmp dword ptr [kGroundIdleMoving]
    }
}

static void __cdecl GroundForceReceive(const DWORD* store)
{
    // CDataStore cursor has passed the opcode. Inspect the server's addon
    // whisper in place, leaving the cursor for the normal chat handler.
    if (!g_groundForceInstalled)
        return;
    DWORD const first = store[2], size = store[3], end = store[4], cursor = store[5];
    if (cursor < first || cursor > end || cursor - first > size)
        return;
    DWORD const length = end - cursor;
    if (length < 30 || length > size - (cursor - first))
        return;
    BYTE const* body = (BYTE const*)store[1] + (cursor - first);
    // CHAT_MSG_WHISPER, LANG_ADDON, empty sender, zero flags, empty receiver.
    static BYTE const header[25] = { 7, 0xFF, 0xFF, 0xFF, 0xFF };
    if (memcmp(body, header, sizeof(header)) != 0)
        return;

    DWORD messageSize;
    memcpy(&messageSize, body + sizeof(header), sizeof(messageSize));
    char const* message = (char const*)body + sizeof(header) + sizeof(messageSize);
    if (messageSize < 10 || messageSize > 160 || messageSize > length - 30 ||
        message[messageSize - 1] != '\0' || memcmp(message, "CCGROUND\t", 9) != 0)
        return;

    GroundForce force;
    unsigned duration;
    char mode;
    if (sscanf_s(message + 9, "%u %llx %c %f %f %f %f %u", &force.map, &force.player,
            &mode, 1u, &force.x, &force.y, &force.z, &force.speed, &duration) != 8 ||
        !force.player || force.player != pGetActiveGuid() || force.map != *kGroundForceMap ||
        (mode != 'R' && mode != 'D') || !duration || duration > 2000 ||
        !_finite(force.x) || !_finite(force.y) || !_finite(force.z) ||
        !_finite(force.speed) || force.speed <= 0.0f || force.speed > 50.0f)
        return;

    force.radial = mode == 'R';
    if (!force.radial && (force.x * force.x + force.y * force.y < 0.99f || force.x * force.x + force.y * force.y > 1.01f))
        return;
    force.expires = GetTickCount() + duration;
    g_groundForces[force.radial ? 0 : 1] = force;
}

static BYTE* g_trampGroundForceReceive = nullptr;
__declspec(naked) static void GroundForceReceiveStub()
{
    __asm {
        pushfd
        cmp esi, 96h
        jne passthrough
        pushad
        push ebx
        call GroundForceReceive
        add esp, 4
        popad
    passthrough:
        popfd
        jmp dword ptr [g_trampGroundForceReceive]
    }
}

static void InstallGroundForce()
{
    static BYTE const idleSig[] = { 0xA9, 0xFF, 0x10, 0xC0, 0x40, 0x74, 0x79 };
    static BYTE const movingSig[] = { 0xE8, 0x91, 0xCF, 0x29, 0x00 };
    static BYTE const receiveSig[] = { 0x53, 0x51, 0x56, 0x52, 0xFF, 0xD0 };
    static BYTE const integrateSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x0C };
    static BYTE const heartbeatSig[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20 };
    if (!VerifySig(kGetActiveGuid, kGetActiveSig, sizeof(kGetActiveSig), "ground force active player") ||
        !VerifySig(kObjectPtr, kObjectPtrSig, sizeof(kObjectPtrSig), "ground force object lookup") ||
        !VerifySig(0x006E9E20, integrateSig, sizeof(integrateSig), "ground force integrator") ||
        !VerifySig(0x0071F0C0, heartbeatSig, sizeof(heartbeatSig), "ground force heartbeat") ||
        !VerifySig(0x006F0AD2, idleSig, sizeof(idleSig), "ground force idle") ||
        !VerifySig(0x006EAD6A, movingSig, sizeof(movingSig), "ground force moving") ||
        !VerifySig(0x00632028, receiveSig, sizeof(receiveSig), "ground force receiver"))
        return;

    pGetActiveGuid = (GetActiveGuid_t)kGetActiveGuid;
    pObjectPtr = (ObjectPtr_t)kObjectPtr;
    BYTE* idleTrampoline = nullptr;
    void* unused = nullptr;
    if (!InstallDetour(0x006F0AD2, idleSig, sizeof(idleSig), kGroundIdleMoving,
            GroundForceIdleStub, &idleTrampoline, &unused, "ground force idle") ||
        !InstallDetour(0x00632028, receiveSig, sizeof(receiveSig), 0x0063202E,
            GroundForceReceiveStub, &g_trampGroundForceReceive, &unused, "ground force receiver"))
        return;

    BYTE* const site = (BYTE*)0x006EAD6A;
    DWORD protection;
    if (!VirtualProtect(site, sizeof(movingSig), PAGE_EXECUTE_READWRITE, &protection))
        return;
    DWORD const offset = DWORD(GroundForceMovingStub) - (DWORD(site) + sizeof(movingSig));
    memcpy(site + 1, &offset, sizeof(offset)); // Keep the native CALL opcode.
    FlushInstructionCache(GetCurrentProcess(), site, sizeof(movingSig));
    DWORD unusedProtection;
    VirtualProtect(site, sizeof(movingSig), protection, &unusedProtection);
    g_groundForceInstalled = true;
    Log("ground force installed");
}
