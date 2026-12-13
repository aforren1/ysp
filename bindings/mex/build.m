function build(name)
%BUILD  Compile the ysp MEX bindings (MATLAB or Octave).
%
%   build()             builds every ysp_*.c in this directory
%   build('parallel')   builds only ysp_parallel.c
%   build('quest')      builds only ysp_quest.c
%   build('rt')         builds only ysp_rt.c
%
%   Run it from any directory:  run('.../bindings/mex/build.m')
%   Each MEX file is written next to its source as ysp_<name>.<mexext>.
%
%   Octave needs the development package (e.g. `octave-dev`) for `mex`.
%   MATLAB needs a configured C compiler (`mex -setup`). With the
%   environment variable YSP_MEX_OPTS set to an options file, every call
%   of mex gets '-f' and that file (macOS with the Command Line Tools and
%   no Xcode: MATLAB's clang_maca64.xml refuses without Xcode's license
%   record; docs/bindings.md, ysp-vis, has the workaround).

    here = fileparts(mfilename('fullpath'));
    root = fullfile(here, '..', '..', 'include'); % include/ysp/ holds the headers
    share = fullfile(here, '..', 'share');        % the shared tables (ysp_audio, ysp_timeline)
    % ysp_audio.c needs miniaudio.h 0.11.25 (CMakeLists.txt's YSP_FETCH_MINIAUDIO
    % pin): from YSP_MINIAUDIO_DIR, or in bindings/mex/miniaudio/.
    ma = getenv('YSP_MINIAUDIO_DIR');
    if isempty(ma) || ~exist(fullfile(ma, 'miniaudio.h'), 'file')
        ma = fullfile(here, 'miniaudio');
    end

    if nargin < 1
        d = dir(fullfile(here, 'ysp_*.c'));
        srcs = {d.name};
    else
        srcs = {sprintf('ysp_%s.c', name)};
    end
    if isempty(srcs)
        error('ysp:build', 'no ysp_*.c sources found in %s', here);
    end

    % Per-source platform gates, mirroring YSP_PLATFORMS_<lib> in
    % CMakeLists.txt. A header #errors on a platform it does not support,
    % which would fail the whole build; skip it with a message instead.
    % The adaptive-method sources (ysp_stair.c, ysp_quest.c, ysp_aep.c,
    % ysp_trials.c) are pure computation and build everywhere; ysp_quest.c
    % and ysp_aep.c define YQST_ASYNC / YAEP_ASYNC themselves, so they
    % compile ysp/rt.h and need only the thread library below. ysp_rt.c
    % (ysp/rt.h itself) is the same: no gate, the thread library only.
    % ysp_pack.c compiles ysp/pack.h and the ysp/json.h it requires; it maps
    % files through the OS (Windows, POSIX) and needs no library.
    % ysp_response.c (ysp/response.h with ysp/input.h) is pure computation
    % too and needs no library.
    % ysp-vis (ysp_vis.c, the core, and the thin ysp_screen.c, ysp_gfx.c,
    % ysp_video.c; docs/bindings.md) is Windows, macOS (arm64, MATLAB) and
    % Linux X11 (MATLAB and Octave): Octave on macOS is not built.
    is_octave = exist('OCTAVE_VERSION', 'builtin') ~= 0;
    is_linux = isunix && ~ismac;
    novis = ismac && is_octave;
    unsupported = {'ysp_parallel.c', ismac; 'ysp_vis.c', novis; 'ysp_screen.c', novis; ...
                   'ysp_gfx.c', novis; 'ysp_video.c', novis};
    % ysp_vis.c links a static SDL3 (3.4.0; 3.4.18 on Linux) and the static text layout
    % (pack/layout.c, Skribidi, HarfBuzz, SheenBidi, libunibreak, budouxc),
    % and gets ANGLE's libEGL and libGLESv2 (.dll, .dylib) beside it, all
    % from third_party/vis/, which tools/vendor_vis.py makes (after
    % tools/vendor_layout.py --write): --sdl msvc --layout msvc for MATLAB,
    % --sdl mingw --layout mingw with Octave's own gcc for Octave, --sdl
    % clang --layout clang on macOS, --sdl gcc --layout gcc on Linux (MATLAB
    % and Octave; no ANGLE there: GLX_OML uses the system's libGL).
    vis = fullfile(here, '..', '..', 'third_party', 'vis');
    dll = '.dll';
    if ismac
        dll = '.dylib';
    end
    if is_linux
        vis_sdl = fullfile(vis, 'sdl3', 'gcc');
        vis_lib = 'libSDL3.a';
        vis_lay = fullfile(vis, 'layout', 'gcc');
        vis_lay_lib = 'libysp_harfbuzz.a';
        vis_tc = 'gcc';
    elseif ismac && ~is_octave
        vis_sdl = fullfile(vis, 'sdl3', 'clang');
        vis_lib = 'libSDL3.a';
        vis_lay = fullfile(vis, 'layout', 'clang');
        vis_lay_lib = 'libysp_harfbuzz.a';
        vis_tc = 'clang';
    elseif is_octave
        vis_sdl = fullfile(vis, 'sdl3', 'mingw');
        vis_lib = 'libSDL3.a';
        vis_lay = fullfile(vis, 'layout', 'mingw');
        vis_lay_lib = 'libysp_harfbuzz.a';
        vis_tc = 'mingw --mingw-bin <Octave>/mingw64/bin';
    else
        vis_sdl = fullfile(vis, 'sdl3', 'msvc');
        vis_lib = 'SDL3-static.lib';
        vis_lay = fullfile(vis, 'layout', 'msvc');
        vis_lay_lib = 'ysp_harfbuzz.lib';
        vis_tc = 'msvc';
    end

    % mex writes its output to the current directory; build next to the
    % sources so the result lands in bindings/mex regardless of the caller's cwd.
    old = cd(here);
    cleanup = onCleanup(@() cd(old));   %#ok<NASGU>
    opts = getenv('YSP_MEX_OPTS');

    for i = 1:numel(srcs)
        k = find(strcmp(unsupported(:, 1), srcs{i}), 1);
        if ~isempty(k) && unsupported{k, 2}
            fprintf('skipping %s: not supported on this platform\n', srcs{i});
            continue;
        end
        if strcmp(srcs{i}, 'ysp_vis.c') && (~exist(fullfile(vis_sdl, 'lib', vis_lib), 'file') || ...
                                            (~is_linux && ~exist(fullfile(vis, 'angle', ['libEGL' dll]), 'file')) || ...
                                            ~exist(fullfile(vis, 'pl_mpeg', 'pl_mpeg.h'), 'file') || ...
                                            ~exist(fullfile(vis_lay, 'lib', vis_lay_lib), 'file'))
            angle = ' --angle';
            if is_linux
                angle = '';
            end
            fprintf('skipping ysp_vis.c: no static SDL3, ANGLE, pl_mpeg or text layout in %s (tools/vendor_layout.py --write, then tools/vendor_vis.py --write%s --pl-mpeg --sdl %s --layout %s)\n', ...
                    vis, angle, vis_tc, strtok(vis_tc));
            continue;
        end
        if strcmp(srcs{i}, 'ysp_audio.c') && ~exist(fullfile(ma, 'miniaudio.h'), 'file')
            fprintf('skipping ysp_audio.c: no miniaudio.h (set YSP_MINIAUDIO_DIR or put it in %s)\n', fullfile(here, 'miniaudio'));
            continue;
        end
        args = {['-I' root], ['-I' share], srcs{i}};
        if ~isempty(opts)
            args = [{'-f', opts}, args];   %#ok<AGROW>
        end
        % The owners of a shared table export ysp_<name>_api_table() too
        % (docs/bindings.md, "Sharing one implementation across modules"),
        % and the ysp-vis core exports ysp_vis_core() to its thin files.
        % MATLAB on Linux and macOS links a MEX file with a list that exports
        % mexFunction alone; this list adds the function.
        if any(strcmp(srcs{i}, {'ysp_audio.c', 'ysp_timeline.c', 'ysp_vis.c'})) && ~ispc && ~exist('OCTAVE_VERSION', 'builtin')
            if strcmp(srcs{i}, 'ysp_vis.c')
                sym = 'ysp_vis_core';
            else
                sym = [srcs{i}(1:end-2) '_api_table'];
            end
            lst = [tempname() '.map'];
            fid = fopen(lst, 'w');
            if ismac
                fprintf(fid, '_mexFunction\n_mexfilerequiredapiversion\n_%s\n', sym);
                flag = ['-Wl,-exported_symbols_list,' lst];
            else
                fprintf(fid, 'MEX { global: mexFunction; mexfilerequiredapiversion; %s; local: *; };\n', sym);
                flag = ['-Wl,--version-script,' lst];
            end
            fclose(fid);
            args(end+1:end+2) = {['LINKEXPORT=' flag], ['LINKEXPORTVER=' flag]};   %#ok<AGROW>
        end
        if strcmp(srcs{i}, 'ysp_eye.c')
            % The fake libeyelink_core ('open' with fake = true) is compiled
            % in from tests/adapt/, so the tests run without the vendor's
            % kit. ws2_32 is the Pupil sockets (MinGW ignores eye.h's
            % #pragma comment); dl is the libeyelink_core load on glibc
            % before 2.34.
            args{end+1} = ['-I' fullfile(here, '..', '..', 'tests', 'adapt')];   %#ok<AGROW>
            if ispc
                args{end+1} = '-lws2_32';   %#ok<AGROW>
            elseif ~ismac
                args{end+1} = '-ldl';   %#ok<AGROW>
            end
        end
        if strcmp(srcs{i}, 'ysp_audio.c')
            args{end+1} = ['-I' ma];   %#ok<AGROW>
            if ~ispc
                % miniaudio loads its backends with dlopen.
                args(end+1:end+2) = {'-ldl', '-lm'};   %#ok<AGROW>
            end
        end
        if strcmp(srcs{i}, 'ysp_dpx.c') && ~ispc
            % ysp/dpx.h loads libdpx at run time (dlopen); glibc before
            % 2.34 keeps dlopen in libdl.
            args(end+1:end+2) = {'-ldl', '-lm'};   %#ok<AGROW>
        end
        if strcmp(srcs{i}, 'ysp_vis.c') && is_linux
            % SDL3's own list is -pthread -lm (tools/vendor_vis.py, the
            % stamp); HarfBuzz needs libstdc++'s operator new; dl for the
            % run-time loads on glibc before 2.34. The static SDL3 and the
            % layout stack stay out of the exported symbols, so a libSDL3.so
            % already in the process cannot take their calls: in MATLAB the
            % version script above makes all but the entry points local; in
            % Octave --exclude-libs does (MATLAB's mex refuses -Wl, flags).
            args = [args, {['-I' fullfile(vis_sdl, 'include')], ['-I' fullfile(vis, 'pl_mpeg')], ['-L' fullfile(vis_sdl, 'lib')], ...
                           ['-I' fullfile(vis_lay, 'include')], ['-L' fullfile(vis_lay, 'lib')]}];   %#ok<AGROW>
            % MP4 through FFmpeg (ysp/video.h, YVID_FFMPEG) when pkg-config
            % finds its development files, unless YSP_VIS_FFMPEG=0. The
            % module then loads the FFmpeg libraries of those major
            % versions at run time.
            [st, ff] = system('pkg-config --cflags libavformat libavcodec libavutil 2>/dev/null');
            if ~strcmp(getenv('YSP_VIS_FFMPEG'), '0') && st == 0
                args = [args, {'-DYVID_FFMPEG'}, strsplit(strtrim(ff))];   %#ok<AGROW>
                args = args(~cellfun(@isempty, args));
                fprintf('ysp_vis.c: YVID_FFMPEG on\n');
            elseif strcmp(getenv('YSP_VIS_FFMPEG'), '1')
                error('ysp:build', 'YSP_VIS_FFMPEG=1, but pkg-config finds no FFmpeg development files');
            else
                fprintf('ysp_vis.c: YVID_FFMPEG off: MP4 is refused; frame sequences and MPEG-1 play\n');
            end
            lay = {'-lysp_vis_layout', '-lysp_skribidi', '-lysp_harfbuzz', '-lysp_sheenbidi', '-lysp_unibreak', '-lysp_budoux'};
            args = [args, lay, {'-lSDL3', '-lstdc++', '-lm', '-ldl'}];   %#ok<AGROW>
            if is_octave
                args(end+1:end+2) = {'-Wl,--exclude-libs,ALL', '-s'};   %#ok<AGROW>
            end
            copyfile(fullfile(vis, 'sdl3', 'LICENSE.txt'), fullfile(here, 'ysp_vis-LICENSE.SDL3.txt'));
            copyfile(fullfile(vis, 'pl_mpeg', 'LICENSE.txt'), fullfile(here, 'ysp_vis-LICENSE.pl_mpeg.txt'));
            lic = {'Skribidi', 'HarfBuzz', 'SheenBidi', 'libunibreak', 'budouxc'};
            for k = 1:numel(lic)
                copyfile(fullfile(vis, 'layout', ['LICENSE.' lic{k} '.txt']), fullfile(here, ['ysp_vis-LICENSE.' lic{k} '.txt']));
            end
        elseif strcmp(srcs{i}, 'ysp_vis.c')
            % The system libraries SDL3.dll imports itself (tools/vendor_vis.py).
            sys = {'-luser32', '-lgdi32', '-lwinmm', '-limm32', '-lole32', '-loleaut32', '-lversion', ...
                   '-luuid', '-ladvapi32', '-lsetupapi', '-lshell32', '-ldinput8'};
            if ismac
                % What libSDL3.a needs (tools/vendor_vis.py, SDL_MAC_LINK),
                % libc++ for HarfBuzz's operator new, and ysp's floor: the
                % static libraries are built for macOS 14.
                sys = {};   % MATLAB's LINKLIBS has -lc++
                fw = {'CoreMedia', 'CoreVideo', 'Cocoa', '-UniformTypeIdentifiers', 'IOKit', 'ForceFeedback', ...
                      'Carbon', 'CoreAudio', 'AudioToolbox', 'AVFoundation', 'Foundation', 'GameController', ...
                      'Metal', 'QuartzCore', '-CoreHaptics'};
                ld = '';
                for k = 1:numel(fw)
                    if fw{k}(1) == '-'
                        ld = [ld ' -Wl,-weak_framework,' fw{k}(2:end)];   %#ok<AGROW>
                    else
                        ld = [ld ' -Wl,-framework,' fw{k}];   %#ok<AGROW>
                    end
                end
                args(end+1:end+2) = {'CFLAGS=$CFLAGS -mmacosx-version-min=14.0', ...
                                     ['LDFLAGS=$LDFLAGS -mmacosx-version-min=14.0' ld]};   %#ok<AGROW>
            end
            args = [args, {['-I' fullfile(vis_sdl, 'include')], ['-I' fullfile(vis, 'pl_mpeg')], ['-L' fullfile(vis_sdl, 'lib')], ...
                           ['-I' fullfile(vis_lay, 'include')], ['-L' fullfile(vis_lay, 'lib')]}];   %#ok<AGROW>
            % The text layout, in link order (tools/vendor_vis.py, LAYOUT_LIBS).
            lay = {'-lysp_vis_layout', '-lysp_skribidi', '-lysp_harfbuzz', '-lysp_sheenbidi', '-lysp_unibreak', '-lysp_budoux'};
            if is_octave
                % Stripped: about 10 MB to 5 MB (docs/winthread_probe.md, section 6).
                args = [args, lay, {'-lSDL3'}, sys, {'-s'}];   %#ok<AGROW>
            elseif ismac
                args = [args, lay, {'-lSDL3'}, sys];   %#ok<AGROW>
            else
                args = [args, lay, {'-lSDL3-static'}, sys];   %#ok<AGROW>
            end
            % Beside the core: ysp/screen.h loads libEGL from the core's own
            % directory (desc.angle_dir), and libEGL loads libGLESv2 from its
            % own. Unchanged: their SHA-256 is tools/vendor_vis.py's.
            copyfile(fullfile(vis, 'angle', ['libEGL' dll]), here);
            copyfile(fullfile(vis, 'angle', ['libGLESv2' dll]), here);
            copyfile(fullfile(vis, 'angle', 'LICENSE.ANGLE.txt'), fullfile(here, 'ysp_vis-LICENSE.ANGLE.txt'));
            copyfile(fullfile(vis, 'sdl3', 'LICENSE.txt'), fullfile(here, 'ysp_vis-LICENSE.SDL3.txt'));
            copyfile(fullfile(vis, 'pl_mpeg', 'LICENSE.txt'), fullfile(here, 'ysp_vis-LICENSE.pl_mpeg.txt'));
            lic = {'Skribidi', 'HarfBuzz', 'SheenBidi', 'libunibreak', 'budouxc'};
            for k = 1:numel(lic)
                copyfile(fullfile(vis, 'layout', ['LICENSE.' lic{k} '.txt']), fullfile(here, ['ysp_vis-LICENSE.' lic{k} '.txt']));
            end
        end
        if ispc
            % Windows async-pulse workers use Win32 threads, so no thread
            % library. ysp/serial.h does need SetupAPI and the registry for
            % port enumeration, and its #pragma comment(lib) reaches MSVC
            % only: MinGW Octave and MATLAB's MinGW-w64 add-on would fail to
            % link with undefined SetupDi*. mex takes -l<name> on both
            % toolchains (it becomes <name>.lib for MSVC), so one spelling
            % covers them.
            % ysp_device.c and ysp_rigfile.c compile ysp/serial.h too.
            if any(strcmp(srcs{i}, {'ysp_serial.c', 'ysp_device.c', 'ysp_rigfile.c'}))
                args(end+1:end+2) = {'-lsetupapi', '-ladvapi32'};   %#ok<AGROW>
            end
        else
            % The async-pulse workers, the async inference threads of
            % ysp_quest.c and ysp_aep.c, and ysp/rt.h's worker and pump in
            % ysp_rt.c use pthreads on Linux/macOS.
            args{end+1} = '-lpthread';   %#ok<AGROW>
        end
        mex(args{:});
        fprintf('built %s (%s) in %s\n', srcs{i}, mexext, here);
    end
end
