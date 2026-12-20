function test_mex_vis_window()
%TEST_MEX_VIS_WINDOW  ysp-vis with a real window: local only, not in CI.
%   Opens a 1280 x 720 window with the bundled ANGLE, draws 2 s with the
%   phase A draw path, routes the window calls through the window thread,
%   pauses 6 s without a call (past the 4.1 to 4.6 s after which Windows
%   marks a window that pumps nothing as hung), draws again, then checks the
%   lifetime rule with a window open: a clear of ysp_gfx leaves the window
%   drawing, and the clear of the last thin file closes it. Then five
%   stimuli made through ysp_gfx draw the same scene, bit for bit, as the
%   same stimuli made in C with ysp/gfx.h's constructors, and instances
%   match single stimuli. The second window gets the foreground as the first
%   did. Two texts made through ysp_gfx draw the same scene, bit for bit,
%   as the same texts made in C with pack/layout and ygfx_crun() (needs
%   Segoe UI and Microsoft YaHei; Windows only). On macOS (METAL, every
%   call on the main thread: ysp_vis.c, MAIN THREAD) the window has no
%   window thread, the pause leaves it without a call, and the caps say
%   METAL's depth, margin and NSEvent stamps; a text in the system font
%   (Arial) draws. On Linux X11 (GLX_OML, no ANGLE, no window thread) the
%   window's flips are Present copies at tier 2, and the texts of the C
%   path use DejaVu Sans and Droid Sans Fallback. About 25 s. Prints PASS
%   with the number of checks. This file is UTF-8.

    global YSP_VISW_CHECKS %#ok<GVMIS>
    YSP_VISW_CHECKS = 0;
    addpath(fileparts(mfilename('fullpath')));
    clear ysp_screen ysp_gfx ysp_video;
    h = ysp_screen('open', 'windowed', true, 'size', [1280 720]);
    try
        g = ysp_gfx('open', h, 0.25);
        line = ysp_screen('describe', h);
        is_linux = isunix && ~ismac;
        angle = '2.1.25848';
        if ismac
            angle = '2.1.28042/b4f8ea825136';
        end
        if is_linux
            c = ysp_screen('caps', h);
            check(strcmp(c.backend, 'glx_oml') && ~isempty(strfind(line, 'backend=glx_oml')), 'GLX_OML: %s', line);
        else
            check(~isempty(strfind(line, angle)), 'the bundled ANGLE: %s', line);
        end
        if ismac
            c = ysp_screen('caps', h);
            check(strcmp(c.backend, 'metal') && c.max_in_flight == 2 && c.margin_ns == int64(2000000) && ...
                  c.os_input_stamps, 'caps: metal, 2 in flight, margin 2 ms, NSEvent stamps');
        end
        % the display the window is on (2.1.0): the describe line names it,
        % and 'find_display' finds it again by name and bounds
        d = ysp_screen('display', h);
        check(numel(d) == 1 && d.id > 0 && ~isempty(strfind(line, sprintf('sdl_display=''%s''(id=%d,%d,%d,%dx%d', ...
              d.name, d.id, d.x, d.y, d.w, d.h))), 'display: %s', line); %#ok<STREMP>
        check(isempty(d.x_display) || (is_linux && ~isempty(strfind(line, [',x_display=' d.x_display ')']))), ...
              'display: x_display %s', d.x_display); %#ok<STREMP>
        all_d = ysp_screen('displays');
        check(any([all_d.id] == d.id) && isfield(all_d, 'x_display'), 'displays: the window''s display, x_display');
        fd = ysp_screen('find_display', d.name, [d.x d.y d.w d.h]);
        check(fd.id == d.id, 'find_display: the window''s display by name and bounds');
        fd = ysp_screen('find_display', d.name, [d.x d.y d.w d.h], []);
        check(fd.id == d.id, 'find_display: a list of [] is no list');
        granted = ~isempty(strfind(line, 'foreground=granted'));
        ysp_screen('title', h, 'ysp-vis MEX test');
        ysp_screen('cursor', h, true);
        ysp_screen('grab', h, false);
        frames(h, g, 120, [1 1 1]);
        ysp_screen('wait_flip', h);
        r = ysp_screen('records', h);
        check(numel(r) == 120 && all(ismember([r.path], [1 2 3])) && all(ismember([r.tier], [1 2 3])), ...
              '120 records on a real path');
        if ismac
            % shown flips are tier 2 (presentedTime); a locked screen gives none
            check(sum([r.tier] == 2) >= 100, '%d of 120 flips shown (tier 2)', sum([r.tier] == 2));
        end
        if is_linux
            % a window is a Present copy (path COMPOSED, 1) with Present's time
            check(all([r.path] == 1) && all([r.tier] == 2), 'Present copies at tier 2');
        end
        fprintf('before the pause: paths %s, tiers %s\n', mat2str(unique([r.path])), mat2str(unique([r.tier])));
        pause(6);                                  % no call: the window thread keeps the window alive
        f = frames(h, g, 60, [0 1 0]);
        ysp_screen('wait_flip', h);
        r = ysp_screen('records', h);
        check(numel(r) == 60 && f.index == 179, '60 frames after the pause');
        fprintf('after the pause: first records [index dropped path tier flags]:\n');
        disp([[r(1:5).index]' [r(1:5).dropped]' [r(1:5).path]' [r(1:5).tier]' [r(1:5).flags]']);
        clear ysp_gfx;
        info = ysp_vis('info');
        check(info.screens == 1 && info.gfx == 1, 'clear ysp_gfx: the window and the gfx stay');
        frames(h, g, 30, [0 0 1]);
        check(true, 'drawing goes on after ysp_gfx loads again');
    catch e
        try, ysp_screen('close', h); catch, end
        rethrow(e);
    end
    clear ysp_screen ysp_gfx ysp_video;            % the last thin file gone: the window closes
    info = ysp_vis('info');
    check(info.users == 0 && info.screens == 0 && info.gfx == 0, 'the last clear closed the window');
    clear ysp_vis;
    pixel_check(granted);
    if ispc || (isunix && ~ismac)
        text_check();
    else
        text_default_check();
    end
    fprintf('PASS test_mex_vis_window (%d checks)\n', YSP_VISW_CHECKS);
end

function f = frames(h, g, n, color)
    for i = 1:n
        f = ysp_screen('begin', h);
        ysp_gfx('begin', g);
        ysp_gfx('rect', g, [0 0 200 120], color);
        ysp_gfx('end', g);
        ysp_screen('flip', h);
    end
end

function check(cond, msg, varargin)
    global YSP_VISW_CHECKS %#ok<GVMIS>
    YSP_VISW_CHECKS = YSP_VISW_CHECKS + 1;
    if ~cond
        error('test_mex_vis_window:fail', ['FAIL: ' msg], varargin{:});
    end
end

function pixel_check(granted)
    % The second window of the process (v0.10.2): in front as the first was.
    % Before, its raise was refused and its records were on no path.
    h = ysp_screen('open', 'windowed', true, 'size', [800 600]);
    try
        g = ysp_gfx('open', h, 'background', 0.5);
        line = ysp_screen('describe', h);
        fg = regexp(line, 'foreground=\S+', 'match', 'once');
        check(~granted || strcmp(fg, 'foreground=granted'), 'the second window in front: %s', fg);
        frames(h, g, 60, [1 1 1]);
        ysp_screen('wait_flip', h);
        r = ysp_screen('records', h);
        check(~granted || all(ismember([r.path], [1 2 3])), 'the second window: records on a real path');
        fprintf('second window: %s, paths %s\n', fg, mat2str(unique([r.path])));
        tw = [ysp_gfx('gabor', g, 'x', -100, 'y', 40, 'ori', 30, 'sf', 1 / 16, 'phase', 0.25, 'sigma', 12, 'contrast', 0.4), ...
              ysp_gfx('grating', g, 'x', 80, 'y', -30, 'w', 120, 'ori', -20, 'sf', 1 / 20, 'contrast', 0.3, ...
                      'aperture', 'circle', 'edge', 'cosine', 'edge_width', 6), ...
              ysp_gfx('shape', g, 'rect', 'w', 160, 'h', 90, 'ori', 10, 'radius', 12, 'color', [0.9 0.2 0.1], ...
                      'stroke', 4, 'stroke_align', 'inside', 'edge', 'gaussian', 'edge_width', 1), ...
              ysp_gfx('shape', g, 'star', 'place', 'top_left', 'anchor', 'top_left', 'x', 20, 'y', 20, 'w', 100, ...
                      'points', 5, 'inner', 0.4, 'color', [0.1 0.8 0.3], 'opacity', 0.75), ...
              ysp_gfx('noise', g, 'x', 150, 'y', 60, 'w', 64, 'check', 4, 'seed', 7, 'dist', 'binary', ...
                      'contrast', 0.25, 'aperture', 'circle')];
        empty = scene(h, g, []);
        for k = 1:numel(tw)
            c = scene(h, g, -(k - 1));                 % C's scene k - 1
            b = scene(h, g, tw(k));
            check(~isequal(b, empty) && isequal(b, c), 'stimulus %d: the same scene, bit for bit, as the C path', k);
        end
        xy = [-150 -60; 0 0; 120 80];
        oris = [0 30 75];
        s3 = zeros(1, 3, 'uint64');
        for k = 1:3
            s3(k) = ysp_gfx('gabor', g, 'sf', 1 / 12, 'sigma', 8, 'x', xy(k, 1), 'y', xy(k, 2), 'ori', oris(k), 'contrast', 0.4);
        end
        L = ysp_gfx('list', g, s3);
        I = ysp_gfx('instances', g, ysp_gfx('gabor', g, 'sf', 1 / 12, 'sigma', 8, 'contrast', 0.4), 3, 'fields', {'xy', 'ori'});
        ysp_gfx('elements', I, 'xy', xy);
        ysp_gfx('elements', I, 'ori', oris);
        % right after a flip, in front: no wait for the screen (screen.h 0.10.3)
        t = tic;
        ysp_gfx('prime', g);
        check(toc(t) < 1, 'prime between frames in under 1 s (%.3f s)', toc(t));
        a = scene(h, g, L);
        b = scene(h, g, I);
        check(max(abs(a(:) - b(:))) < 2e-5 && max(abs(a(:) - 0.5)) > 0.1, 'instances match single stimuli (within 2e-5)');
    catch e
        try, ysp_screen('close', h); catch, end
        rethrow(e);
    end
    ysp_screen('close', h);
end

% One frame's scene (h x w x 4 single): what draws it (handles), or C's
% scene -k for k <= 0.
function P = scene(h, g, what)
    ysp_screen('begin', h);
    ysp_gfx('begin', g);
    if isa(what, 'uint64')
        ysp_gfx('draw', g, what);
    elseif ~isempty(what)
        ysp_gfx('_c_scene', g, -what);
    end
    ysp_gfx('end', g);
    P = ysp_gfx('read_scene', g, [0 0 800 600]);
    ysp_screen('flip', h);
end

% A text in the system font (Arial on macOS) draws.
function text_default_check()
    h = ysp_screen('open', 'windowed', true, 'size', [800 600]);
    try
        g = ysp_gfx('open', h, 'background', 0.5);
        t = ysp_gfx('text', g, 'Hello, world', 'size', 40, 'color', [1 1 1]);
        st = ysp_gfx('get', t, 'stamp');
        check(~isempty(strfind(st, 'Arial.ttf#0=')) && ysp_gfx('get', t, 'missing') == 0, 'text in Arial: %s', st);
        empty = text_scene(h, g, []);
        b = text_scene(h, g, t);
        check(~isequal(b, empty), 'the text draws');
    catch e
        try, ysp_screen('close', h); catch, end
        rethrow(e);
    end
    ysp_screen('close', h);
end

% The texts of the C path (yv_ctext_setup() in bindings/share/ysp_vis_text.h)
% made through ysp_gfx, compared scene by scene.
function text_check()
    % the system's default font and the C path's CJK fallback
    % (ysp_vis_text.h, yv_default_font_path and yv_ctext_cjk_path)
    if ispc
        fonts = fullfile(getenv('WINDIR'), 'Fonts');
        files = {fullfile(fonts, 'segoeui.ttf'), fullfile(fonts, 'msyh.ttc')};
    else
        files = {'/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', ...
                 '/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf'};
    end
    h = ysp_screen('open', 'windowed', true, 'size', [800 600]);
    try
        g = ysp_gfx('open', h, 'background', 0.25);
        ysp_gfx('_c_text_setup', g);
        f = ysp_gfx('font', g, files);
        tw = [ysp_gfx('text', g, 'Hello, world', 'size', 40, 'x', -120, 'y', -80, 'color', [0.9 0.6 0.2]), ...
              ysp_gfx('text', g, 'Ab 中文 مرحبا 12', 'font', f, 'size', 36, 'width', 220, 'align', 'start', ...
                      'line_height', 1.2, 'spans', [1 2 0.1 0.8 0.2 0], 'color', [0.8 0.8 0.8], 'ori', 20, ...
                      'place', 'top_left', 'anchor', 'top_left', 'x', 60, 'y', 300)];
        empty = text_scene(h, g, []);
        for k = 1:numel(tw)
            c = text_scene(h, g, k - 1);
            b = text_scene(h, g, tw(k));
            check(~isequal(b, empty) && isequal(b, c), 'text %d: the same scene, bit for bit, as the C path', k);
        end
    catch e
        try, ysp_screen('close', h); catch, end
        rethrow(e);
    end
    ysp_screen('close', h);
end

function P = text_scene(h, g, what)
    ysp_screen('begin', h);
    ysp_gfx('begin', g);
    if isa(what, 'uint64')
        ysp_gfx('draw', g, what);
    elseif ~isempty(what)
        ysp_gfx('_c_text', g, what);
    end
    ysp_gfx('end', g);
    P = ysp_gfx('read_scene', g, [0 0 800 600]);
    ysp_screen('flip', h);
end
