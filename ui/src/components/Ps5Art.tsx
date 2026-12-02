/** Cable-free PS5 illustration reused by the restored dashboard card. */
export function Ps5Art() {
  return (
    <svg className="ps5-art" viewBox="0 0 180 430" role="img" aria-label="PlayStation 5" preserveAspectRatio="xMidYMid meet">
      <defs>
        <linearGradient id="ps5Shell" x1="0" y1="0" x2="1" y2="1">
          <stop offset="0" stopColor="#f2f5f5" />
          <stop offset=".42" stopColor="#dce3e6" />
          <stop offset=".78" stopColor="#c3cfd4" />
          <stop offset="1" stopColor="#a7b7be" />
        </linearGradient>
        <linearGradient id="ps5ShellR" x1="0" y1="0" x2="1" y2="0">
          <stop offset="0" stopColor="#c8d4d8" />
          <stop offset=".55" stopColor="#dfe6e8" />
          <stop offset="1" stopColor="#a9bac1" />
        </linearGradient>
        <linearGradient id="ps5Core" x1="0" y1="0" x2="1" y2="0">
          <stop offset="0" stopColor="#2b3b45" />
          <stop offset=".22" stopColor="#111c22" />
          <stop offset=".55" stopColor="#070d11" />
          <stop offset=".82" stopColor="#101b21" />
          <stop offset="1" stopColor="#263740" />
        </linearGradient>
        <radialGradient id="ps5Shadow" cx="50%" cy="50%" r="50%">
          <stop offset="0" stopColor="#000000" stopOpacity=".55" />
          <stop offset=".66" stopColor="#000000" stopOpacity=".2" />
          <stop offset="1" stopColor="#000000" stopOpacity="0" />
        </radialGradient>
      </defs>
      <g transform="translate(10 10)">
        <ellipse cx="85" cy="404" rx="96" ry="13" fill="url(#ps5Shadow)" />
        <ellipse cx="85" cy="400" rx="74" ry="8" fill="#070c10" opacity=".7" />
        <path d="M44 382H126L136 402H34Z" fill="#0b1419" />
        <path d="M34 400H136" stroke="rgba(222,226,228,.14)" strokeWidth=".8" />
        <path d="M56 32C56 22 64 16 76 14H94C106 16 114 22 114 32V366C114 376 106 382 94 384H76C64 382 56 376 56 366Z" fill="url(#ps5Core)" stroke="rgba(222,226,228,.17)" strokeWidth=".8" />
        <path d="M60 30H110" stroke="rgba(255,255,255,.12)" strokeWidth="1.2" />
        <g stroke="rgba(222,226,228,.12)" strokeWidth="1">
          <path d="M72 28h26M72 33h26M72 38h26M72 43h26" />
        </g>
        <path d="M85 22V376" stroke="rgba(222,226,228,.055)" strokeWidth=".8" />
        <path d="M62 92V306" stroke="#9dcbff" strokeWidth="2.2" opacity=".7" />
        <path d="M62 98V300" stroke="#d6ecff" strokeWidth="6" opacity=".06" />
        <path d="M108 72V304" stroke="rgba(222,226,228,.08)" strokeWidth=".8" />
        <path d="M58 28C38 16 18 26 12 50V330C12 358 24 376 46 384C54 386 58 380 58 370V40C58 34 58 30 58 28Z" fill="url(#ps5Shell)" stroke="rgba(255,255,255,.38)" strokeWidth=".8" />
        <path d="M112 28C132 16 152 26 158 50V330C158 358 146 376 124 384C116 386 112 380 112 370V40C112 34 112 30 112 28Z" fill="url(#ps5ShellR)" stroke="rgba(255,255,255,.28)" strokeWidth=".8" />
        <path d="M58 32V370M112 32V370" stroke="rgba(4,10,13,.34)" strokeWidth="1.8" />
        <path d="M17 54C15 64 15 76 15 88M153 54C155 64 155 76 155 88" stroke="rgba(255,255,255,.5)" strokeWidth="1" />
        <g stroke="rgba(32,48,57,.16)" strokeWidth="1">
          <path d="M16 330l13 10M20 320l13 10M24 310l13 10" />
          <path d="M154 330l-13 10M150 320l-13 10M146 310l-13 10" />
        </g>
        <rect x="118" y="252" width="34" height="2.4" rx="1.2" fill="#1b2a31" opacity=".85" />
        <path d="M118 251.5H152" stroke="rgba(255,255,255,.22)" strokeWidth=".5" />
        <rect x="70" y="350" width="13" height="5" rx="1.1" fill="#050a0d" stroke="rgba(222,226,228,.26)" strokeWidth=".55" />
        <rect x="90" y="351" width="9" height="3" rx="1.1" fill="#050a0d" stroke="rgba(222,226,228,.26)" strokeWidth=".55" />
        <circle cx="104" cy="58" r="1.8" fill="none" stroke="rgba(222,226,228,.45)" strokeWidth=".6" />
        <text x="85" y="343" textAnchor="middle" fill="rgba(222,226,228,.4)" fontSize="5.6" letterSpacing="2">PS5</text>
      </g>
    </svg>
  );
}
