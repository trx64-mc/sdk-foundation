# SPDX-License-Identifier: GPL-3.0-or-later
"""`trx64mc-cli setup-publish` (T342.06; replaces CoreExample's tools/register.py): a fake GitHub (test_registration.FakeGitHub), no network, no real
secret, keys made up in a temp folder.

Two kinds of test. Those with `reg_state` stand in for the registration (registry._register, tested in test_registration.py) and run everywhere.
Those of TestWithRegistry run the real registration against a CHECKOUT OF THE REGISTRY (T342_REGISTRY_CHECKOUT, as test_registration.py) and are
skipped, with the reason, without it. Every test of the first kind asserts that the private key is in no output and no argument list.
"""
import contextlib
import io
import json
import os
import subprocess
import unittest
from unittest import mock

import support
import test_registration as tr
from trx64mc import publishsetup, registry, report
from trx64mc.registry import GitHubError
from trx64mc.report import InputError

setUpModule, tearDownModule = tr.setUpModule, tr.tearDownModule
needs_keygen = unittest.skipUnless(registry.programs()["ssh-keygen"], "ssh-keygen is not installed")

REPO = "alice/demo"
TOML = '# the core\n[fork]\ncores = ["demo"]   # my cores\n\n[registry]\n# T239.4.5: the registry call of a tag. Off until tools/register.py sets publish = true.\npublish = false\nrepository = "trx64-mc/registry"\nmaintainer = ""\nstate = "experimental"\n'


def text_of(r):
    out = io.StringIO()
    report.emit(r, False, out)
    return out.getvalue()


def fake_register(state, url="https://github.com/trx64-mc/registry/pull/9", fail=None):
    """What registry._register leaves in the report for a state of the account's registration."""
    calls = []

    def reg(r, args, gh, ask, stack, setup=False):
        calls.append(args)
        r.data.update({"login": gh.login(), "project": args.project, "registration": state})
        if fail:
            r.check("github", report.FAILED, fail)
        elif state == "approved":
            r.check("registration", report.OK, "%s is in maintainers.toml with this key: approved" % gh.login())
        elif state == "pending":
            r.check("registration", report.NOTICE, "the registration of %s is submitted and waits for the team: %s" % (gh.login(), url))
            r.data["pull_request"] = url
    reg.calls = calls
    return reg


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = support.tempdir(self)
        self.gh = tr.FakeGitHub(project=REPO)
        self.folder = os.path.join(self.tmp, "demo")
        os.makedirs(self.folder)
        self.toml = os.path.join(self.folder, "trx64.toml")
        tr.wr(self.toml, TOML)
        tr.in_folder(self, self.folder)
        self.keyfile = None
        self.private = None

    def make_key(self, name="key", passphrase=""):
        d = os.path.join(self.tmp, name)
        os.makedirs(d)
        k = os.path.join(d, "k")
        subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", passphrase, "-C", "trx64-registry-alice", "-f", k], check=True,
                       stdin=subprocess.DEVNULL)
        return k

    def use_key(self):
        self.keyfile = self.make_key()
        self.private = tr.rd(self.keyfile, "r")

    def run_setup(self, *extra, gh=None, ask=None, state="approved", reg=None, key=True, registry_checkout=None):
        argv = ["setup-publish"] + (["--key", self.keyfile] if key and self.keyfile else []) + list(extra)
        if registry_checkout:
            argv += ["--registry-checkout", registry_checkout]
        args = tr.parse(argv)
        self.reg = reg or fake_register(state)
        patch = mock.patch.object(registry, "_register", self.reg) if registry_checkout is None else contextlib.nullcontext()
        with patch:
            r, err = tr.silent(publishsetup.setup_cmd, args, gh=gh or self.gh, ask=ask or (lambda q: "Replace" not in q))
        self.err = err
        return r

    def toml_text(self):
        return tr.rd(self.toml, "r")

    def safe(self, r, gh=None):
        """The private key is in no output (report, json, prompts) and in no argument list; the typed token is nowhere but in the store."""
        gh = gh or self.gh
        body = [ln for ln in self.private.splitlines() if ln and "PRIVATE KEY" not in ln][0]
        shown = text_of(r) + json.dumps(r.to_dict()) + self.err
        self.assertNotIn(body, shown)
        self.assertNotIn("PRIVATE KEY", shown)
        self.assertNotIn(gh.typed_token, shown)
        for c in gh.calls:
            self.assertNotIn(body, " ".join(c["argv"]))
            self.assertNotIn(gh.typed_token, " ".join(c["argv"]))
        for w in gh.writes:
            self.assertNotIn(body, json.dumps(w, default=str))

    @staticmethod
    def check(r, cid):
        return next((c for c in r.checks if c["id"] == cid), None)


@needs_keygen
class TestSetup(Base):
    def setUp(self):
        super().setUp()
        self.use_key()

    def test_a_registered_account_sets_the_key_the_token_and_trx64_toml_and_the_private_key_is_nowhere_else(self):
        r = self.run_setup()
        self.assertEqual((r.exit_code(), r.status), (0, "ok"), text_of(r))
        self.assertEqual(self.gh.secret_store[REPO], {"REGISTRY_SSH_KEY": self.private, "REGISTRY_TOKEN": self.gh.typed_token})
        # the key went on the standard input, the token was asked by gh itself: the CLI saw neither a token nor a key in an argument
        self.assertEqual([(c["argv"][3], c["stdin"] is not None) for c in self.gh.calls], [("REGISTRY_SSH_KEY", True), ("REGISTRY_TOKEN", False)])
        t = self.toml_text()
        self.assertIn("publish = true\n", t)
        self.assertIn('maintainer = "alice"\n', t)
        self.assertIn("[fork]\ncores = [\"demo\"]   # my cores\n", t)       # comments and other lines stay
        self.assertIn("# T239.4.5: the registry call of a tag.\n", t)        # the note that said "off until register.py" is gone
        self.assertNotIn("register.py", t)
        self.assertIn('state = "experimental"\n', t)
        self.assertIn("commit and push trx64.toml", " ".join(r.next_steps))
        self.assertEqual(r.data["not_done"], [])
        self.safe(r)

    def test_a_second_run_finds_everything_set_and_says_so_and_changes_nothing(self):
        self.run_setup()
        before, calls = self.toml_text(), len(self.gh.calls)
        r = self.run_setup()
        self.assertEqual((r.exit_code(), r.status), (0, "ok"), text_of(r))
        self.assertIsNotNone(self.check(r, "already"))
        self.assertIn("already", self.check(r, "secret-key")["message"])
        self.assertEqual((self.toml_text(), len(self.gh.calls)), (before, calls))
        self.assertEqual(r.data["done"], [])
        self.safe(r)

    def test_a_second_repository_of_the_same_account_uses_the_same_key_and_registers_nothing_again(self):
        self.run_setup()
        second = tr.FakeGitHub(project="alice/other")
        second.secret_store, second.typed_token = {}, "ghp_other_repository"
        other = os.path.join(self.tmp, "other")
        os.makedirs(other)
        tr.wr(os.path.join(other, "trx64.toml"), TOML)
        os.chdir(other)
        r = self.run_setup(gh=second)
        self.assertEqual((r.exit_code(), r.data["project"]), (0, "alice/other"), text_of(r))
        self.assertEqual(second.secret_store["alice/other"]["REGISTRY_SSH_KEY"], self.private)
        self.assertEqual(second.writes, [], "no registration write")
        self.assertIn("publish = true", tr.rd(os.path.join(other, "trx64.toml"), "r"))
        self.assertEqual(self.gh.secret_store.get("alice/other"), None, "the first repository's store is not touched")
        self.safe(r, second)

    def test_a_registration_that_waits_for_the_team_does_not_stop_the_setup(self):
        r = self.run_setup(state="pending")
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertIn("waits for the team", self.check(r, "registration-waits")["message"])
        self.assertIn("REGISTRY_SSH_KEY", self.gh.secret_store[REPO])
        self.assertIn("publish = true", self.toml_text())
        self.safe(r)

    def test_the_example_itself_is_refused_before_anything_is_asked_or_written(self):
        for name in ("trx64-mc/core-example", "Jondalar/TRX64U-MC-CoreExample"):
            gh = tr.FakeGitHub(project=name)
            r = self.run_setup(gh=gh)
            self.assertEqual(r.exit_code(), 1)
            self.assertIn("not in the example", self.check(r, "repository")["message"])
            self.assertEqual((gh.calls, gh.secret_store, self.toml_text()), ([], {}, TOML))
        self.assertEqual(self.reg.calls, [])
        r = self.run_setup("--repo", "trx64-mc/core-example", gh=tr.FakeGitHub(project=REPO))
        self.assertEqual(r.exit_code(), 1)

    def test_a_folder_without_trx64_toml_or_a_bad_repo_name_is_bad_input(self):
        os.remove(self.toml)
        with self.assertRaises(InputError):
            self.run_setup()
        tr.wr(self.toml, TOML)
        with self.assertRaises(InputError):
            self.run_setup("--repo", "not a repo")

    def test_a_key_with_a_passphrase_is_refused_with_what_to_do_and_nothing_is_changed(self):
        locked = self.make_key("locked", passphrase="open sesame")
        self.keyfile = locked
        r = self.run_setup()
        self.assertEqual(r.exit_code(), 1)
        m = self.check(r, "key-passphrase")["message"]
        self.assertIn("passphrase", m)
        self.assertIn("ssh-keygen -p", m)
        self.assertIn("--key", m)
        self.assertEqual((self.gh.calls, self.gh.secret_store, self.toml_text(), self.reg.calls), ([], {}, TOML, []))
        self.assertNotIn("open sesame", text_of(r))

    def test_a_file_that_is_no_key_is_bad_input(self):
        tr.wr(self.keyfile, "not a key\n")
        with self.assertRaises(InputError):
            self.run_setup()

    def test_dry_run_shows_every_write_and_writes_nothing(self):
        r = self.run_setup("--dry-run")
        self.assertEqual((r.exit_code(), r.data["state"]), (0, "dry-run"), text_of(r))
        plan = " ".join(r.data["plan"])
        self.assertIn("REGISTRY_SSH_KEY", plan)
        self.assertIn("REGISTRY_TOKEN", plan)
        self.assertIn("https://github.com/settings/tokens/new?scopes=public_repo%2Cworkflow", r.data["token_page"])
        self.assertIn("publish = true", self.check(r, "dry-run")["message"])
        self.assertEqual((self.gh.calls, self.gh.secret_store, self.toml_text()), ([], {REPO: {}}, TOML))
        self.safe(r)

    def test_no_answer_yes_writes_nothing(self):
        asked = []
        r = self.run_setup(ask=lambda q: asked.append(q) or False)
        self.assertEqual((r.data["state"], r.exit_code()), ("cancelled", 0))
        self.assertEqual((self.gh.calls, self.gh.secret_store, self.toml_text()), ([], {REPO: {}}, TOML))
        self.assertIn("REGISTRY", " ".join(r.data["plan"]))
        self.assertEqual(len(asked), 1, "one question for all remote writes")

    def test_the_token_without_a_terminal_is_a_command_to_run_and_trx64_toml_waits(self):
        self.gh.terminal = False
        r = self.run_setup()
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual(r.status, "notice")
        m = self.check(r, "secret-token")["message"]
        self.assertIn("gh secret set REGISTRY_TOKEN --repo alice/demo", m)
        self.assertIn("https://github.com/settings/tokens/new?", m)
        self.assertEqual(set(self.gh.secret_store[REPO]), {"REGISTRY_SSH_KEY"})
        self.assertEqual(self.toml_text(), TOML, "publish is not turned on without the token")
        self.assertIn("run `trx64mc-cli setup-publish` again", " ".join(r.next_steps))
        self.assertTrue(any("REGISTRY_TOKEN" in t for t in r.data["not_done"]))
        # the person runs the command, then runs this again: only trx64.toml is left
        self.gh.secret_store[REPO]["REGISTRY_TOKEN"] = "typed-elsewhere"
        r2 = self.run_setup()
        self.assertEqual((r2.exit_code(), r2.status), (0, "ok"), text_of(r2))
        self.assertIn("publish = true", self.toml_text())
        self.assertEqual([c["argv"][3] for c in self.gh.calls], ["REGISTRY_SSH_KEY"], "the key secret was not written twice")
        self.safe(r2)

    def test_an_existing_token_is_kept_by_default_and_replaced_only_when_asked(self):
        self.gh.secret_store[REPO] = {"REGISTRY_TOKEN": "old", "REGISTRY_SSH_KEY": "old key"}
        questions = []
        r = self.run_setup(ask=lambda q: questions.append(q) or False)       # the person answers no (the default)
        self.assertEqual(self.gh.secret_store[REPO], {"REGISTRY_TOKEN": "old", "REGISTRY_SSH_KEY": "old key"})
        self.assertIn("Replace", questions[0])
        self.assertIn("kept", self.check(r, "secret-token")["message"])
        self.assertIn("publish = true", self.toml_text(), "the secrets exist: trx64.toml is set")
        # --yes answers the write question, not this one
        tr.wr(self.toml, TOML)
        questions.clear()
        r = self.run_setup("--yes", ask=lambda q: questions.append(q) or True)
        self.assertEqual((questions, self.gh.secret_store[REPO]["REGISTRY_TOKEN"]), ([], "old"))
        # the person says yes, or names --new-token
        r = self.run_setup(ask=lambda q: True)
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_TOKEN"], self.gh.typed_token)
        self.gh.secret_store[REPO]["REGISTRY_TOKEN"] = "old"
        self.run_setup("--new-token", "--yes")
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_TOKEN"], self.gh.typed_token)

    def test_an_existing_key_secret_is_left_alone_until_the_key_changes_or_it_is_resent(self):
        self.gh.secret_store[REPO] = {"REGISTRY_SSH_KEY": "from before", "REGISTRY_TOKEN": "t"}
        r = self.run_setup()
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_SSH_KEY"], "from before")
        self.assertEqual(self.gh.calls, [])
        r = self.run_setup("--resend-key")
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_SSH_KEY"], self.private)
        self.gh.secret_store[REPO]["REGISTRY_SSH_KEY"] = "from before"
        self.run_setup("--replace-key")
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_SSH_KEY"], self.private)
        self.safe(r)

    def test_a_stop_in_the_middle_says_what_was_done_and_the_next_run_continues(self):
        self.gh.fail_secret = {"REGISTRY_TOKEN"}                    # gh stops at the token (the person cancelled the prompt)
        r = self.run_setup()
        self.assertEqual(r.exit_code(), 1, text_of(r))
        s = self.check(r, "summary")["message"]
        self.assertIn("done: secret REGISTRY_SSH_KEY.", s)
        self.assertIn("Not done: REGISTRY_TOKEN; trx64.toml", s)
        self.assertEqual((set(self.gh.secret_store[REPO]), self.toml_text()), ({"REGISTRY_SSH_KEY"}, TOML))
        self.gh.fail_secret = set()
        r = self.run_setup()
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual([c["argv"][3] for c in self.gh.calls if c["stdin"] is not None], ["REGISTRY_SSH_KEY"], "the key secret is not written again")
        self.assertEqual(set(self.gh.secret_store[REPO]), {"REGISTRY_SSH_KEY", "REGISTRY_TOKEN"})
        self.assertIn("publish = true", self.toml_text())
        # a stop at the key: nothing after it
        self.gh.secret_store[REPO], self.gh.fail_secret = {}, {"REGISTRY_SSH_KEY"}
        tr.wr(self.toml, TOML)
        r = self.run_setup()
        self.assertEqual(r.exit_code(), 1)
        self.assertEqual((self.gh.secret_store[REPO], self.toml_text()), ({}, TOML))
        self.assertNotIn(self.private.splitlines()[1], text_of(r))

    def test_secrets_that_cannot_be_read_stop_before_any_write(self):
        self.gh.down.add(REPO)
        r = self.run_setup()
        self.assertEqual(r.exit_code(), 1)
        self.assertIn("admin rights", self.check(r, "secrets")["message"])
        self.assertEqual((self.gh.calls, self.toml_text()), ([], TOML))

    def test_a_failed_registration_stops_the_setup_and_says_what_was_not_done(self):
        r = self.run_setup(reg=fake_register("none", fail="the Registry cannot be reached"))
        self.assertEqual(r.exit_code(), 1)
        self.assertIn("Not done: the registration and the setup of the repository", self.check(r, "summary")["message"])
        self.assertEqual((self.gh.calls, self.gh.secret_store, self.toml_text()), ([], {}, TOML))

    def test_a_trx64_toml_without_a_registry_table_gets_one_and_the_folder_may_be_below_it(self):
        tr.wr(self.toml, "[fork]\ncores = [\"demo\"]\n")
        sub = os.path.join(self.folder, "cores")
        os.makedirs(sub)
        os.chdir(sub)
        r = self.run_setup()
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual(self.toml_text(), '[fork]\ncores = ["demo"]\n\n[registry]\npublish = true\nmaintainer = "alice"\n')


class TestAdapter(unittest.TestCase):
    def test_a_redirected_output_is_no_terminal(self):
        """gh asks only with input and output on a terminal; else it would read the token from the input in the open."""
        class Tty:
            def __init__(self, on):
                self.on = on

            def isatty(self):
                return self.on

        gh = registry.GitHub()
        for i, o, e, want in ((True, True, True, True), (True, False, True, False), (False, True, True, False), (True, True, False, False)):
            with mock.patch.object(registry.sys, "stdin", Tty(i)), mock.patch.object(registry.sys, "stdout", Tty(o)), mock.patch.object(registry.sys, "stderr", Tty(e)):
                got = gh.has_terminal()
            self.assertEqual(got, want)

    def test_the_key_goes_on_the_standard_input_and_a_failure_does_not_repeat_it(self):
        calls = []

        def run(cmd, **kw):
            calls.append((cmd, kw))
            return subprocess.CompletedProcess(cmd, 1 if "BAD" in cmd else 0, stdout="", stderr="gh: HTTP 403: forbidden\n")
        gh = registry.GitHub(run=run)
        gh.set_secret("a/b", "REGISTRY_SSH_KEY", "-----BEGIN PRIVATE KEY-----\nSECRETBODY\n")
        cmd, kw = calls[0]
        self.assertEqual((os.path.basename(cmd[0]), cmd[1:]), ("gh", ["secret", "set", "REGISTRY_SSH_KEY", "--repo", "a/b"]))
        self.assertEqual(kw["input"], "-----BEGIN PRIVATE KEY-----\nSECRETBODY\n")
        self.assertNotIn("SECRETBODY", " ".join(cmd))
        with self.assertRaises(GitHubError) as e:
            gh.set_secret("a/b", "BAD", "SECRETBODY")
        self.assertNotIn("SECRETBODY", str(e.exception))

    def test_the_token_is_asked_by_gh_on_the_terminal_the_cli_passes_no_input_and_captures_nothing(self):
        calls = []

        def run(cmd, **kw):
            calls.append((cmd, kw))
            return subprocess.CompletedProcess(cmd, 0)
        registry.GitHub(run=run).set_secret_asking("a/b", "REGISTRY_TOKEN")
        cmd, kw = calls[0]
        self.assertEqual(cmd[1:], ["secret", "set", "REGISTRY_TOKEN", "--repo", "a/b"])
        self.assertFalse({"input", "capture_output", "stdin", "stdout", "stderr"} & set(kw))

    def test_the_secrets_are_names_only(self):
        def run(cmd, **kw):
            return subprocess.CompletedProcess(cmd, 0, stdout=json.dumps({"total_count": 1, "secrets": [{"name": "REGISTRY_TOKEN"}]}), stderr="")
        self.assertEqual(registry.GitHub(run=run).secrets("a/b"), {"REGISTRY_TOKEN"})

        def gone(cmd, **kw):
            return subprocess.CompletedProcess(cmd, 1, stdout="", stderr="gh: Not Found (HTTP 404)")
        with self.assertRaises(GitHubError):
            registry.GitHub(run=gone).secrets("a/b")

    def test_the_new_setting_up_text_and_the_old_script_notes(self):
        t = publishsetup.set_registry_keys('[registry]\npublish = false   # x\nrepository = "Jondalar/TRX64U-MC-CoreRegistry"\n'
                                           '# T239.4.5: the registry call. Off until the registry repository exists.\n', "bob")
        self.assertEqual(t, '[registry]\nmaintainer = "bob"\npublish = true\nrepository = "trx64-mc/registry"\n# T239.4.5: the registry call.\n')

    def test_the_command_is_listed_with_its_options(self):
        p = tr.parse(["setup-publish", "--dry-run", "--yes", "--repo", "a/b", "--key", "k", "--replace-key", "--resend-key", "--new-token"])
        self.assertEqual((p.command, p.repo), ("setup-publish", "a/b"))


@tr.needs_registry
@needs_keygen
class TestWithRegistry(Base):
    """The real registration, as `register` runs it, inside setup-publish."""

    def setUp(self):
        tr.restore_registry()
        super().setUp()
        self.gh = tr.FakeGitHub(project=REPO)
        self.keyfile = os.path.join(self.tmp, "fresh", "k")            # none yet: the first run makes it
        p = mock.patch("time.sleep")
        p.start()
        self.addCleanup(p.stop)

    def go(self, *extra, **kw):
        r = self.run_setup(*extra, registry_checkout=tr._work["path"], **kw)
        if self.private is None and os.path.isfile(self.keyfile):
            self.private = tr.rd(self.keyfile, "r")
        return r

    def test_the_first_repository_registers_the_account_and_sets_the_repository_up(self):
        r = self.go()
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual(r.data["state"], "submitted")
        self.assertTrue(any("registration of alice submitted" in d for d in r.data["done"]))
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_SSH_KEY"], self.private)
        self.assertIn("publish = true", self.toml_text())
        self.assertEqual(len(self.gh.prs), 1)
        self.safe(r)
        # the key was placed once, mode 600
        self.assertTrue(os.path.isfile(self.keyfile))

    def test_a_second_repository_after_the_first_finds_the_registration_pending_and_opens_no_second_one(self):
        self.go()
        n = len(self.gh.writes)
        other = os.path.join(self.tmp, "other")
        os.makedirs(other)
        tr.wr(os.path.join(other, "trx64.toml"), TOML)
        os.chdir(other)
        r = self.go("--repo", "alice/other")
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual(r.data["registration"], "pending")
        self.assertEqual(len(self.gh.writes), n, "no second registration write")
        self.assertIn("REGISTRY_SSH_KEY", self.gh.secret_store["alice/other"])
        self.safe(r)
        # approved by the team: the next run says approved
        tr.add_maintainer("alice", r.data["key"]["public"])
        r = self.go("--repo", "alice/other")
        self.assertEqual((r.data["registration"], r.exit_code()), ("approved", 0))

    def test_the_key_is_missing_here_and_the_account_has_another_one_registered(self):
        other, other_pub = tr.make_key(self.tmp, name="elsewhere")
        tr.add_maintainer("alice", other_pub)
        r = self.go()
        self.assertEqual(r.exit_code(), 1, text_of(r))
        m = self.check(r, "key-choice")["message"]
        self.assertIn("another signing key", m)
        self.assertIn("--key FILE", m)
        self.assertIn("--replace-key", m)
        self.assertIn("Nothing was changed", m)
        self.assertEqual((self.gh.calls, self.gh.secret_store, self.toml_text(), self.gh.writes), ([], {}, TOML, []))
        self.assertFalse(os.path.exists(self.keyfile), "no key is made when the account has one")

    def test_a_key_here_that_is_not_the_registered_one_stops_with_the_choices(self):
        self.keyfile = self.make_key("here")
        self.private = tr.rd(self.keyfile, "r")
        other, other_pub = tr.make_key(self.tmp, name="elsewhere")
        tr.add_maintainer("alice", other_pub)
        r = self.go()
        self.assertEqual(r.exit_code(), 1, text_of(r))
        self.assertIn("another signing key", self.check(r, "key-choice")["message"])
        self.assertEqual((self.gh.calls, self.gh.secret_store, self.toml_text(), self.gh.writes), ([], {}, TOML, []))
        self.safe(r)

    def test_a_registration_that_holds_another_key_stops_and_names_the_choices(self):
        first = self.make_key("first")
        args = tr.parse(["register", "--registry-checkout", tr._work["path"], "--key", first])
        tr.silent(registry.register_cmd, args, gh=self.gh, ask=lambda q: True)
        self.keyfile = self.make_key("second")
        self.private = tr.rd(self.keyfile, "r")
        r = self.go()
        self.assertEqual(r.exit_code(), 1, text_of(r))
        self.assertIn("holds another key", self.check(r, "key-choice")["message"])
        self.assertEqual((self.gh.calls, self.gh.secret_store, self.toml_text()), ([], {}, TOML))

    def test_replace_key_puts_this_key_into_the_account_and_goes_on(self):
        other, other_pub = tr.make_key(self.tmp, name="elsewhere")
        tr.add_maintainer("alice", other_pub)
        self.keyfile = self.make_key("here")
        self.private = tr.rd(self.keyfile, "r")
        r = self.go("--replace-key")
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_SSH_KEY"], self.private)
        self.safe(r)

    def test_a_lost_key_is_replaced_here_and_the_second_repository_takes_the_new_one_before_the_merge(self):
        """The case of discussion MultiCore #492: the account is registered, its key is gone, there are two repositories."""
        _, lost_pub = tr.make_key(self.tmp, name="lost")
        tr.add_maintainer("alice", lost_pub)
        r = self.go("--replace-key")
        self.assertEqual(r.exit_code(), 0, text_of(r))
        new = tr.rd(self.keyfile, "r")
        self.assertEqual(self.gh.secret_store[REPO]["REGISTRY_SSH_KEY"], new)
        pulls = [w for w in self.gh.writes if w[1].endswith("/pulls")]
        self.assertEqual(len(pulls), 1)
        other = REPO + "-two"
        r = self.go("--repo", other)
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual(r.data["registration"], "pending")
        self.assertEqual(self.gh.secret_store[other]["REGISTRY_SSH_KEY"], new)
        self.assertEqual(len([w for w in self.gh.writes if w[1].endswith("/pulls")]), 1)

    def test_a_dry_run_registers_nothing_and_sets_nothing(self):
        r = self.go("--dry-run")
        self.assertEqual(r.exit_code(), 0, text_of(r))
        self.assertEqual((self.gh.writes, self.gh.calls, self.toml_text(), os.path.exists(self.keyfile)), ([], [], TOML, False))
        self.assertIn("REGISTRY_SSH_KEY", " ".join(r.data["plan"]))


if __name__ == "__main__":
    unittest.main()
