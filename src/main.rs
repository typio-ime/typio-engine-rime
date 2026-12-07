use std::collections::HashMap;
use std::ffi::{CStr, CString};
use std::fs::{self, File};
use std::os::fd::FromRawFd;
use std::path::PathBuf;

use typio_engine_protocol::{
    read_frame, write_frame, Availability, Candidate, Command, Composition, EngineHello,
    EngineKind, Frame, HostHello, KeyEvent, KeyResult, KeyState, MessageType, Mode, ModeSalience,
    PreeditFormat, PreeditSegment, Reply, ReplyRecord, Request, SchemaDefault, SchemaField,
    ENGINE_PROTOCOL_FD,
};

mod rime_ffi;
use rime_ffi::*;

const KEY_SHIFT_L: u32 = 0xffe1;
const KEY_SHIFT_R: u32 = 0xffe2;

// Typio modifier flags
const TYPIO_MOD_SHIFT: u32 = 1 << 0;
const TYPIO_MOD_CAPSLOCK: u32 = 1 << 1;
const TYPIO_MOD_CTRL: u32 = 1 << 2;
const TYPIO_MOD_ALT: u32 = 1 << 3;
const TYPIO_MOD_SUPER: u32 = 1 << 4;
const TYPIO_MOD_NUMLOCK: u32 = 1 << 5;

// Rime modifier masks
const RIME_SHIFT_MASK: i32 = 1 << 0;
const RIME_LOCK_MASK: i32 = 1 << 1;
const RIME_CONTROL_MASK: i32 = 1 << 2;
const RIME_MOD1_MASK: i32 = 1 << 3;
const RIME_MOD2_MASK: i32 = 1 << 4;
const RIME_MOD4_MASK: i32 = 1 << 6;
const RIME_RELEASE_MASK: i32 = 1 << 30;

struct SessionState {
    session_id: RimeSessionId,
    shift_held: bool,
    shift_only: bool,
}

struct Engine {
    api: *mut RimeApi,
    shared_data_dir: PathBuf,
    user_data_dir: PathBuf,
    sessions: HashMap<u64, SessionState>,
}

fn typio_to_rime_modifiers(mods: u32, is_release: bool) -> i32 {
    let mut mask = 0i32;
    if (mods & TYPIO_MOD_SHIFT) != 0 {
        mask |= RIME_SHIFT_MASK;
    }
    if (mods & TYPIO_MOD_CAPSLOCK) != 0 {
        mask |= RIME_LOCK_MASK;
    }
    if (mods & TYPIO_MOD_CTRL) != 0 {
        mask |= RIME_CONTROL_MASK;
    }
    if (mods & TYPIO_MOD_ALT) != 0 {
        mask |= RIME_MOD1_MASK;
    }
    if (mods & TYPIO_MOD_NUMLOCK) != 0 {
        mask |= RIME_MOD2_MASK;
    }
    if (mods & TYPIO_MOD_SUPER) != 0 {
        mask |= RIME_MOD4_MASK;
    }
    if is_release {
        mask |= RIME_RELEASE_MASK;
    }
    mask
}

impl Engine {
    fn new(data_dir: &str) -> Self {
        let user_data_dir = if !data_dir.is_empty() {
            PathBuf::from(data_dir).join("rime")
        } else if let Ok(home) = std::env::var("HOME") {
            PathBuf::from(home).join(".local/share/typio/rime")
        } else {
            PathBuf::from("/tmp/typio-rime")
        };

        let shared_data_dir = PathBuf::from("/usr/share/rime-data");

        let api = unsafe { rime_get_api() };

        Self {
            api,
            shared_data_dir,
            user_data_dir,
            sessions: HashMap::new(),
        }
    }

    fn init(&mut self) -> Result<(), String> {
        if self.api.is_null() {
            return Err("librime API not available".to_string());
        }

        let _ = fs::create_dir_all(&self.user_data_dir);

        let shared_c = CString::new(self.shared_data_dir.to_string_lossy().as_bytes())
            .map_err(|e| e.to_string())?;
        let user_c = CString::new(self.user_data_dir.to_string_lossy().as_bytes())
            .map_err(|e| e.to_string())?;
        let dist_name = CString::new("Rime").unwrap();
        let dist_code = CString::new("typio-engine-rime").unwrap();
        let dist_ver = CString::new("0.3.3").unwrap();
        let app_name = CString::new("rime.typio").unwrap();

        let mut traits = RimeTraits {
            shared_data_dir: shared_c.as_ptr(),
            user_data_dir: user_c.as_ptr(),
            distribution_name: dist_name.as_ptr(),
            distribution_code_name: dist_code.as_ptr(),
            distribution_version: dist_ver.as_ptr(),
            app_name: app_name.as_ptr(),
            min_log_level: 1,
            ..Default::default()
        };

        unsafe {
            let api = &*self.api;
            if let Some(setup) = api.setup {
                setup(&mut traits);
            }
            if let Some(initialize) = api.initialize {
                initialize(&mut traits);
            }
            if let Some(start_maintenance) = api.start_maintenance {
                start_maintenance(0);
            }
        }

        Ok(())
    }

    fn get_or_create_session(&mut self, context_id: u64) -> RimeSessionId {
        if let Some(session) = self.sessions.get(&context_id) {
            unsafe {
                if let Some(find_session) = (*self.api).find_session {
                    if find_session(session.session_id) != 0 {
                        return session.session_id;
                    }
                }
            }
        }

        let session_id = unsafe {
            if let Some(create_session) = (*self.api).create_session {
                create_session()
            } else {
                0
            }
        };

        self.sessions.insert(
            context_id,
            SessionState {
                session_id,
                shift_held: false,
                shift_only: false,
            },
        );

        session_id
    }

    fn get_mode(&self, session_id: RimeSessionId) -> Mode {
        if self.api.is_null() || session_id == 0 {
            return Mode {
                id: "zh".to_string(),
                label: "Rime".to_string(),
                display_label: Some("中".to_string()),
                icon: Some("typio-rime-symbolic".to_string()),
                profile_id: None,
                profile_label: None,
                description: None,
                is_active: true,
                salience: ModeSalience::Quiet,
            };
        }

        unsafe {
            let api = &*self.api;
            let mut status = RimeStatus::default();
            let mut schema_id_str = "luna_pinyin".to_string();
            let mut schema_name_str = "Rime".to_string();
            let mut is_ascii = false;

            if let Some(get_status) = api.get_status {
                if get_status(session_id, &mut status) != 0 {
                    if !status.schema_id.is_null() {
                        schema_id_str = CStr::from_ptr(status.schema_id)
                            .to_string_lossy()
                            .into_owned();
                    }
                    if !status.schema_name.is_null() {
                        schema_name_str = CStr::from_ptr(status.schema_name)
                            .to_string_lossy()
                            .into_owned();
                    }
                    is_ascii = status.is_ascii_mode != 0;

                    if let Some(free_status) = api.free_status {
                        free_status(&mut status);
                    }
                }
            }

            if is_ascii {
                Mode {
                    id: format!("{schema_id_str}_ascii"),
                    label: format!("{schema_name_str} (Latin)"),
                    display_label: Some("A".to_string()),
                    icon: Some("typio-rime-latin-symbolic".to_string()),
                    profile_id: Some(schema_id_str),
                    profile_label: Some(schema_name_str),
                    description: Some("Latin input mode".to_string()),
                    is_active: true,
                    salience: ModeSalience::Quiet,
                }
            } else {
                Mode {
                    id: schema_id_str.clone(),
                    label: schema_name_str.clone(),
                    display_label: Some("中".to_string()),
                    icon: Some("typio-rime-symbolic".to_string()),
                    profile_id: Some(schema_id_str),
                    profile_label: Some(schema_name_str),
                    description: Some("Chinese input mode".to_string()),
                    is_active: true,
                    salience: ModeSalience::Quiet,
                }
            }
        }
    }

    fn extract_output(&self, session_id: RimeSessionId, records: &mut Vec<ReplyRecord>) -> bool {
        if self.api.is_null() || session_id == 0 {
            return false;
        }

        let mut produced_output = false;

        unsafe {
            let api = &*self.api;

            // 1. Commit text
            let mut commit = RimeCommit::default();
            if let Some(get_commit) = api.get_commit {
                if get_commit(session_id, &mut commit) != 0 {
                    if !commit.text.is_null() {
                        let text = CStr::from_ptr(commit.text).to_string_lossy().into_owned();
                        if !text.is_empty() {
                            records.push(ReplyRecord::Commit(text));
                            produced_output = true;
                        }
                    }
                    if let Some(free_commit) = api.free_commit {
                        free_commit(&mut commit);
                    }
                }
            }

            // 2. Composition & candidates
            let mut ctx = RimeContext::default();
            if let Some(get_context) = api.get_context {
                if get_context(session_id, &mut ctx) != 0 {
                    let mut preedit_text = String::new();
                    if !ctx.composition.preedit.is_null() {
                        preedit_text = CStr::from_ptr(ctx.composition.preedit)
                            .to_string_lossy()
                            .into_owned();
                    }

                    let mut candidates = Vec::new();
                    let num_cands = ctx.menu.num_candidates as usize;
                    if num_cands > 0 && !ctx.menu.candidates.is_null() {
                        for i in 0..num_cands {
                            let cand_ptr = ctx.menu.candidates.add(i);
                            if !(*cand_ptr).text.is_null() {
                                let c_text = CStr::from_ptr((*cand_ptr).text)
                                    .to_string_lossy()
                                    .into_owned();
                                let c_comment = if !(*cand_ptr).comment.is_null() {
                                    Some(
                                        CStr::from_ptr((*cand_ptr).comment)
                                            .to_string_lossy()
                                            .into_owned(),
                                    )
                                } else {
                                    None
                                };
                                candidates.push(Candidate {
                                    text: c_text,
                                    comment: c_comment,
                                    label: None,
                                });
                            }
                        }
                    }

                    if !preedit_text.is_empty() || !candidates.is_empty() {
                        let composition = Composition {
                            segments: if preedit_text.is_empty() {
                                Vec::new()
                            } else {
                                vec![PreeditSegment {
                                    text: preedit_text,
                                    format: PreeditFormat::Underline,
                                }]
                            },
                            cursor_pos: ctx.composition.cursor_pos,
                            candidates,
                            page: ctx.menu.page_no,
                            page_size: ctx.menu.page_size,
                            total: ctx.menu.num_candidates,
                            selected: ctx.menu.highlighted_candidate_index,
                            has_prev: ctx.menu.page_no > 0,
                            has_next: ctx.menu.is_last_page == 0,
                            host_managed_selection: 0,
                        };
                        records.push(ReplyRecord::Composition(composition));
                        produced_output = true;
                    } else {
                        records.push(ReplyRecord::Composition(Composition::default()));
                    }

                    if let Some(free_context) = api.free_context {
                        free_context(&mut ctx);
                    }
                }
            }
        }

        produced_output
    }

    fn process_key(&mut self, event: KeyEvent, records: &mut Vec<ReplyRecord>) {
        let session_id = self.get_or_create_session(event.context_id);
        let is_shift = event.keysym == KEY_SHIFT_L || event.keysym == KEY_SHIFT_R;

        // Bare Shift handling
        if is_shift {
            let session = self.sessions.get_mut(&event.context_id).unwrap();
            if event.state == KeyState::Press {
                session.shift_held = true;
                session.shift_only = true;
                records.push(ReplyRecord::KeyResult(KeyResult::Handled));
                return;
            } else {
                let was_shift_only = session.shift_held && session.shift_only;
                session.shift_held = false;
                session.shift_only = false;

                if was_shift_only {
                    unsafe {
                        let api = &*self.api;
                        let ascii_opt = CString::new("ascii_mode").unwrap();
                        let was_ascii = api
                            .get_option
                            .map(|f| f(session_id, ascii_opt.as_ptr()) != 0)
                            .unwrap_or(false);
                        if let Some(set_option) = api.set_option {
                            set_option(
                                session_id,
                                ascii_opt.as_ptr(),
                                if was_ascii { 0 } else { 1 },
                            );
                        }
                        if let Some(clear_comp) = api.clear_composition {
                            clear_comp(session_id);
                        }
                    }
                    records.push(ReplyRecord::Composition(Composition::default()));
                    records.push(ReplyRecord::ActiveMode(self.get_mode(session_id)));
                    records.push(ReplyRecord::KeyResult(KeyResult::Handled));
                    return;
                } else {
                    records.push(ReplyRecord::KeyResult(KeyResult::NotHandled));
                    return;
                }
            }
        }

        if let Some(session) = self.sessions.get_mut(&event.context_id) {
            if session.shift_held {
                session.shift_only = false;
            }
        }

        if event.state == KeyState::Release {
            records.push(ReplyRecord::KeyResult(KeyResult::NotHandled));
            return;
        }

        let rime_mask = typio_to_rime_modifiers(event.modifiers, false);
        let handled = unsafe {
            let api = &*self.api;
            if let Some(process_key) = api.process_key {
                process_key(session_id, event.keysym as i32, rime_mask) != 0
            } else {
                false
            }
        };

        let produced_output = self.extract_output(session_id, records);
        records.push(ReplyRecord::ActiveMode(self.get_mode(session_id)));

        if handled || produced_output {
            records.push(ReplyRecord::KeyResult(KeyResult::Handled));
        } else {
            records.push(ReplyRecord::KeyResult(KeyResult::NotHandled));
        }
    }

    fn commit_candidate(&mut self, context_id: u64, index: i32, records: &mut Vec<ReplyRecord>) {
        let session_id = self.get_or_create_session(context_id);
        unsafe {
            let api = &*self.api;
            if let Some(select_candidate) = api.select_candidate_on_current_page {
                select_candidate(session_id, index as usize);
            }
        }
        let _ = self.extract_output(session_id, records);
        records.push(ReplyRecord::ActiveMode(self.get_mode(session_id)));
        records.push(ReplyRecord::Ok);
    }

    fn list_modes(&self, records: &mut Vec<ReplyRecord>) {
        if self.api.is_null() {
            return;
        }
        unsafe {
            let api = &*self.api;
            let mut list = RimeSchemaList::default();
            if let Some(get_schema_list) = api.get_schema_list {
                if get_schema_list(&mut list) != 0 && !list.list.is_null() {
                    for i in 0..list.size {
                        let item = list.list.add(i);
                        if !(*item).schema_id.is_null() {
                            let s_id = CStr::from_ptr((*item).schema_id)
                                .to_string_lossy()
                                .into_owned();
                            let s_name = if !(*item).name.is_null() {
                                CStr::from_ptr((*item).name).to_string_lossy().into_owned()
                            } else {
                                s_id.clone()
                            };
                            records.push(ReplyRecord::Mode(Mode {
                                id: s_id.clone(),
                                label: s_name.clone(),
                                display_label: Some("中".to_string()),
                                icon: Some("typio-rime-symbolic".to_string()),
                                profile_id: Some(s_id),
                                profile_label: Some(s_name),
                                description: None,
                                is_active: false,
                                salience: ModeSalience::Quiet,
                            }));
                        }
                    }
                    if let Some(free_schema_list) = api.free_schema_list {
                        free_schema_list(&mut list);
                    }
                }
            }
        }
    }
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut channel = unsafe { File::from_raw_fd(ENGINE_PROTOCOL_FD) };

    let engine_hello = EngineHello {
        engine: "rime".to_string(),
        kind: EngineKind::Keyboard,
        schema: vec![
            SchemaField {
                key: "engines.rime.schema".to_string(),
                default: SchemaDefault::String("".to_string()),
                label: Some("Rime Schema".to_string()),
                section: Some("engine".to_string()),
                minimum: 0,
                maximum: 0,
                step: 0,
                options: Vec::new(),
                runtime_property: None,
            },
            SchemaField {
                key: "engines.rime.shared_data_dir".to_string(),
                default: SchemaDefault::String("/usr/share/rime-data".to_string()),
                label: Some("Shared Data Directory".to_string()),
                section: Some("engine".to_string()),
                minimum: 0,
                maximum: 0,
                step: 0,
                options: Vec::new(),
                runtime_property: None,
            },
            SchemaField {
                key: "engines.rime.user_data_dir".to_string(),
                default: SchemaDefault::String("".to_string()),
                label: Some("User Data Directory".to_string()),
                section: Some("engine".to_string()),
                minimum: 0,
                maximum: 0,
                step: 0,
                options: Vec::new(),
                runtime_property: None,
            },
        ],
    };

    write_frame(
        &mut channel,
        &Frame::new(MessageType::EngineHello, 0, engine_hello.encode()),
    )?;

    let host_frame = match read_frame(&mut channel) {
        Ok(f) => f,
        Err(typio_engine_protocol::ProtocolError::Io(_)) => return Ok(()),
        Err(e) => return Err(e.into()),
    };

    if host_frame.message_type != MessageType::HostHello || host_frame.request_id != 0 {
        return Err("expected HOST_HELLO with request id 0".into());
    }

    let host_hello = HostHello::decode(&host_frame.payload)?;
    let mut engine = Engine::new(&host_hello.data_dir);

    loop {
        let frame = read_frame(&mut channel)?;
        if frame.message_type != MessageType::Request || frame.request_id == 0 {
            return Err("expected REQUEST with nonzero request id".into());
        }

        let request = Request::decode(&frame.payload)?;
        if request == Request::Shutdown {
            unsafe {
                if !engine.api.is_null() {
                    if let Some(finalize) = (*engine.api).finalize {
                        finalize();
                    }
                }
            }
            return Ok(());
        }

        let records = match request {
            Request::Initialize => {
                let _ = engine.init();
                vec![ReplyRecord::Ok]
            }
            Request::Availability => vec![ReplyRecord::Availability(Availability::Ready)],
            Request::FocusIn(ctx_id) => {
                let sid = engine.get_or_create_session(ctx_id);
                vec![
                    ReplyRecord::ActiveMode(engine.get_mode(sid)),
                    ReplyRecord::Ok,
                ]
            }
            Request::FocusOut(_) => vec![ReplyRecord::Ok],
            Request::Reset(ctx_id) => {
                let sid = engine.get_or_create_session(ctx_id);
                unsafe {
                    if !engine.api.is_null() {
                        if let Some(clear_comp) = (*engine.api).clear_composition {
                            clear_comp(sid);
                        }
                    }
                }
                vec![
                    ReplyRecord::Composition(Composition::default()),
                    ReplyRecord::ActiveMode(engine.get_mode(sid)),
                    ReplyRecord::Ok,
                ]
            }
            Request::Deactivate | Request::ReloadConfig => vec![ReplyRecord::Ok],
            Request::ProcessKey(event) => {
                let mut recs = Vec::new();
                engine.process_key(event, &mut recs);
                recs
            }
            Request::CommitCandidate { context_id, index } => {
                let mut recs = Vec::new();
                engine.commit_candidate(context_id, index, &mut recs);
                recs
            }
            Request::ListModes => {
                let mut recs = Vec::new();
                engine.list_modes(&mut recs);
                recs
            }
            Request::GetActiveMode(ctx_id) => {
                let sid = engine.get_or_create_session(ctx_id);
                vec![ReplyRecord::ActiveMode(engine.get_mode(sid))]
            }
            Request::SetActiveMode {
                context_id,
                mode_id,
            } => {
                let sid = engine.get_or_create_session(context_id);
                if let Some(mode_id) = mode_id {
                    let is_ascii = mode_id.ends_with("_ascii") || mode_id == "ascii";
                    let schema_id = mode_id.strip_suffix("_ascii").unwrap_or(&mode_id);
                    unsafe {
                        if !engine.api.is_null() {
                            let api = &*engine.api;
                            let ascii_opt = CString::new("ascii_mode").unwrap();
                            if let Some(set_option) = api.set_option {
                                set_option(sid, ascii_opt.as_ptr(), if is_ascii { 1 } else { 0 });
                            }
                            if let Some(select_schema) = api.select_schema {
                                if let Ok(s_c) = CString::new(schema_id) {
                                    select_schema(sid, s_c.as_ptr());
                                }
                            }
                        }
                    }
                }
                vec![
                    ReplyRecord::ActiveMode(engine.get_mode(sid)),
                    ReplyRecord::Ok,
                ]
            }
            Request::ListCommands => vec![
                ReplyRecord::Command(Command {
                    id: "deploy".to_string(),
                    label: "Deploy Rime Schemas".to_string(),
                }),
                ReplyRecord::Command(Command {
                    id: "sync".to_string(),
                    label: "Sync User Dictionary".to_string(),
                }),
            ],
            Request::InvokeCommand(cmd) => {
                unsafe {
                    if !engine.api.is_null() {
                        let api = &*engine.api;
                        if cmd == "deploy" {
                            if let Some(start_maintenance) = api.start_maintenance {
                                start_maintenance(1);
                            }
                        } else if cmd == "sync" {
                            if let Some(sync_user_data) = api.sync_user_data {
                                sync_user_data();
                            }
                        }
                    }
                }
                vec![ReplyRecord::Ok]
            }
            Request::ProcessAudio(_) => vec![ReplyRecord::Error("NOT_SUPPORTED".to_string())],
            Request::Cancel(_) => vec![ReplyRecord::Ok],
            Request::Shutdown => unreachable!(),
        };

        write_frame(
            &mut channel,
            &Frame::new(
                MessageType::Response,
                frame.request_id,
                Reply { records }.encode(),
            ),
        )?;
    }
}
