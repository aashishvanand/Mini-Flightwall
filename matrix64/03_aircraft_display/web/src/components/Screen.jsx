import { useEffect, useRef, useState } from 'react';
import Box from '@mui/material/Box';

const SCREENSHOT_POLL_MS = 1000;

// The bezel-framed live panel view -- polls /debug/screenshot.bmp, which is
// a BMP dump of the exact frame the physical 64x64 panel is showing right
// now, no camera needed. The next frame is only requested once the previous
// one has loaded (or failed), so a slow board never piles up requests, and
// polling pauses while the tab is hidden.
export default function Screen() {
  const [src, setSrc] = useState(null);
  const timer = useRef(null);

  useEffect(() => {
    let stopped = false;
    const next = () => {
      if (stopped || document.hidden) return;
      const url = `/debug/screenshot.bmp?t=${Date.now()}`;
      const img = new Image();
      img.onload = () => {
        if (stopped) return;
        setSrc(url);
        timer.current = setTimeout(next, SCREENSHOT_POLL_MS);
      };
      img.onerror = () => {
        if (!stopped) timer.current = setTimeout(next, SCREENSHOT_POLL_MS * 3);
      };
      img.src = url;
    };
    const onVisible = () => {
      if (!document.hidden) {
        clearTimeout(timer.current);
        next();
      }
    };
    document.addEventListener('visibilitychange', onVisible);
    next();
    return () => {
      stopped = true;
      clearTimeout(timer.current);
      document.removeEventListener('visibilitychange', onVisible);
    };
  }, []);

  return (
    <Box
      sx={{
        bgcolor: '#000',
        border: '1px solid',
        borderColor: 'divider',
        borderRadius: 2,
        p: { xs: 2, sm: 3 },
        display: 'flex',
        justifyContent: 'center',
      }}
    >
      {/* aspect-ratio lives on this wrapper, not the <img> -- as a flex
          item the <img> gets stretched to fill the row's cross-axis size
          (flex's default align-items: stretch), which fights its own
          aspect-ratio and renders it non-square. The wrapper is the flex
          item instead; the image just fills it. The panel is a fixed
          64x64 (PANEL_RES_X/Y in the firmware), so this is always a
          square regardless of viewport width. */}
      <Box sx={{ width: '100%', maxWidth: 480, aspectRatio: '1 / 1', position: 'relative' }}>
        {src && <Box
          component="img"
          src={src}
          alt="live panel preview"
          sx={{
            position: 'absolute',
            inset: 0,
            width: '100%',
            height: '100%',
            objectFit: 'contain',
            imageRendering: 'pixelated',
            display: 'block',
          }}
        />}
      </Box>
    </Box>
  );
}
