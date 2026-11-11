# -*- coding: utf-8 -*-

#-------------------------------------------------------------------------
# drawElements Quality Program utilities
# --------------------------------------
#
# Copyright 2015 The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
#-------------------------------------------------------------------------

import os
import sys
import shutil
import tarfile
import zipfile
import hashlib
import argparse
import subprocess
import ssl
import stat
import platform
import logging
import threading
import concurrent.futures

scriptPath = os.path.join(os.path.dirname(__file__), "..", "scripts")
sys.path.insert(0, scriptPath)

from ctsbuild.common import *

EXTERNAL_DIR = os.path.realpath(os.path.normpath(os.path.dirname(__file__)))

SYSTEM_NAME = platform.system()

# Packages are fetched in worker threads, which never receive KeyboardInterrupt.
# On Ctrl-C the main thread sets STOP and terminates the running commands; the
# workers then raise Interrupted instead of treating the failure as a reason to
# retry. Interrupted is not an Exception, so "except Exception" lets it through.
STOP = threading.Event()
RUNNING_PROCESSES = set()
RUNNING_PROCESSES_LOCK = threading.Lock()

class Interrupted (BaseException):
    pass

def checkStop ():
    if STOP.is_set():
        raise Interrupted()

def terminateRunningProcesses ():
    with RUNNING_PROCESSES_LOCK:
        for process in RUNNING_PROCESSES:
            try:
                process.terminate()
            except OSError:
                pass

def computeChecksum (data):
    return hashlib.sha256(data).hexdigest()

def onReadonlyRemoveError (func, path, exc_info):
    os.chmod(path, stat.S_IWRITE)
    os.unlink(path)

def forceRemoveTree (path):
    # Robust shutil.rmtree: tolerates missing paths, read-only files, and
    # directories lacking read/execute bits (sometimes produced by CMake
    # builds inside postCheckout trees). Chmod each subdir during its
    # parent's visit so os.walk can descend into it on the next iteration.
    if not os.path.exists(path):
        return
    def _chmod(p):
        try:
            os.chmod(p, stat.S_IRWXU)
        except OSError:
            pass
    _chmod(path)
    for root, dirs, files in os.walk(path):
        for name in dirs + files:
            _chmod(os.path.join(root, name))
    shutil.rmtree(path, onerror=onReadonlyRemoveError)

class Source:
    def __init__(self, baseDir, extractDir):
        self.baseDir = baseDir
        self.extractDir = extractDir

    def clean (self):
        fullDstPath = os.path.join(EXTERNAL_DIR, self.baseDir, self.extractDir)
        # Remove read-only first
        readonlydir = os.path.join(fullDstPath, ".git")
        if os.path.exists(readonlydir):
            logging.debug("Deleting " + readonlydir)
            shutil.rmtree(readonlydir, onerror = onReadonlyRemoveError)
        if os.path.exists(fullDstPath):
            logging.debug("Deleting " + fullDstPath)
            shutil.rmtree(fullDstPath, ignore_errors=False)

class SourcePackage (Source):
    def __init__(self, url, checksum, baseDir, extractDir = "src", postExtract=None):
        Source.__init__(self, baseDir, extractDir)
        self.url = url
        self.filename = os.path.basename(self.url)
        self.checksum = checksum
        self.archiveDir = "packages"
        self.postExtract = postExtract

    def clean (self):
        Source.clean(self)
        self.removeArchives()

    def update (self, cmdProtocol = None, force = False):
        checkStop()
        if not self.isArchiveUpToDate():
            self.fetchAndVerifyArchive()

        checkStop()
        if self.getExtractedChecksum() != self.checksum:
            Source.clean(self)
            self.extract()
            self.storeExtractedChecksum(self.checksum)

    def removeArchives (self):
        archiveDir = os.path.join(EXTERNAL_DIR, self.baseDir, self.archiveDir)
        if os.path.exists(archiveDir):
            logging.debug("Deleting " + archiveDir)
            shutil.rmtree(archiveDir, ignore_errors=False)

    def isArchiveUpToDate (self):
        archiveFile = os.path.join(EXTERNAL_DIR, self.baseDir, self.archiveDir, self.filename)
        if os.path.exists(archiveFile):
            return computeChecksum(readBinaryFile(archiveFile)) == self.checksum
        else:
            return False

    def getExtractedChecksumFilePath (self):
        return os.path.join(EXTERNAL_DIR, self.baseDir, self.archiveDir, "extracted")

    def getExtractedChecksum (self):
        extractedChecksumFile = self.getExtractedChecksumFilePath()

        if os.path.exists(extractedChecksumFile):
            return readFile(extractedChecksumFile)
        else:
            return None

    def storeExtractedChecksum (self, checksum):
        checksum_bytes = checksum.encode("utf-8")
        writeBinaryFile(self.getExtractedChecksumFilePath(), checksum_bytes)

    def connectToUrl (self, url):
        result = None

        if sys.version_info < (3, 0):
            from urllib2 import urlopen
        else:
            from urllib.request import urlopen

        if args.insecure:
            print("Ignoring certificate checks")
            ssl_context = ssl._create_unverified_context()
            result = urlopen(url, context=ssl_context)
        else:
            result = urlopen(url)

        return result

    def fetchAndVerifyArchive (self):
        print("Fetching %s" % self.url)

        req = self.connectToUrl(self.url)
        data = req.read()
        checksum = computeChecksum(data)
        dstPath = os.path.join(EXTERNAL_DIR, self.baseDir, self.archiveDir, self.filename)

        if checksum != self.checksum:
            raise Exception("Checksum mismatch for %s, expected %s, got %s" % (self.filename, self.checksum, checksum))

        if not os.path.exists(os.path.dirname(dstPath)):
            os.makedirs(os.path.dirname(dstPath))

        writeBinaryFile(dstPath, data)

    def extract (self):
        print("Extracting %s to %s/%s" % (self.filename, self.baseDir, self.extractDir))

        srcPath = os.path.join(EXTERNAL_DIR, self.baseDir, self.archiveDir, self.filename)
        tmpPath = os.path.join(EXTERNAL_DIR, ".extract-tmp-%s" % self.baseDir)
        dstPath = os.path.join(EXTERNAL_DIR, self.baseDir, self.extractDir)

        isZipFile = self.filename.endswith(".zip")

        if isZipFile:
            archive = zipfile.ZipFile(srcPath)
        else:
            archive = tarfile.open(srcPath)

        if os.path.exists(tmpPath):
            shutil.rmtree(tmpPath, ignore_errors=False)

        os.mkdir(tmpPath)

        if (not isZipFile) and sys.version_info >= (3, 13):
            archive.extractall(tmpPath, filter='data') # Safe extraction of tar file data.
        else:
            archive.extractall(tmpPath)
        archive.close()

        extractedEntries = os.listdir(tmpPath)
        if len(extractedEntries) != 1 or not os.path.isdir(os.path.join(tmpPath, extractedEntries[0])):
            raise Exception("%s doesn't contain single top-level directory" % self.filename)

        topLevelPath = os.path.join(tmpPath, extractedEntries[0])

        if not os.path.exists(dstPath):
            os.mkdir(dstPath)

        for entry in os.listdir(topLevelPath):
            if os.path.exists(os.path.join(dstPath, entry)):
                raise Exception("%s exists already" % entry)

            shutil.move(os.path.join(topLevelPath, entry), dstPath)

        shutil.rmtree(tmpPath, ignore_errors=True)

        if self.postExtract != None:
            self.postExtract(dstPath)

class SourceFile (Source):
    def __init__(self, url, filename, checksum, baseDir, extractDir = "src"):
        Source.__init__(self, baseDir, extractDir)
        self.url = url
        self.filename = filename
        self.checksum = checksum

    def update (self, cmdProtocol = None, force = False):
        checkStop()
        if not self.isFileUpToDate():
            Source.clean(self)
            self.fetchAndVerifyFile()

    def isFileUpToDate (self):
        file = os.path.join(EXTERNAL_DIR, self.baseDir, self.extractDir, self.filename)
        if os.path.exists(file):
            data = readFile(file)
            return computeChecksum(data.encode('utf-8')) == self.checksum
        else:
            return False

    def connectToUrl (self, url):
        result = None

        if sys.version_info < (3, 0):
            from urllib2 import urlopen
        else:
            from urllib.request import urlopen

        if args.insecure:
            print("Ignoring certificate checks")
            ssl_context = ssl._create_unverified_context()
            result = urlopen(url, context=ssl_context)
        else:
            result = urlopen(url)

        return result

    def fetchAndVerifyFile (self):
        print("Fetching %s" % self.url)

        req = self.connectToUrl(self.url)
        data = req.read()
        checksum = computeChecksum(data)
        dstPath = os.path.join(EXTERNAL_DIR, self.baseDir, self.extractDir, self.filename)

        if checksum != self.checksum:
            raise Exception("Checksum mismatch for %s, expected %s, got %s" % (self.filename, self.checksum, checksum))

        if not os.path.exists(os.path.dirname(dstPath)):
            os.mkdir(os.path.dirname(dstPath))

        writeBinaryFile(dstPath, data)

class GitRepo (Source):
    def __init__(self, httpsUrl, sshUrl, revision, baseDir, extractDir = "src", removeTags = [], patch = "", postCheckout = None):
        Source.__init__(self, baseDir, extractDir)
        self.httpsUrl = httpsUrl
        self.sshUrl = sshUrl
        self.revision = revision
        self.removeTags = removeTags
        self.patch = patch
        self.postCheckout = postCheckout

    def fetchRevision(self, url, path):
        # Fetch only the pinned commit. Any other pin is fetched as a tag, into
        # a local tag so that checkout finds it; a pin that is neither (a short
        # SHA or a branch name) fails here and fetchPinned falls back to the
        # full history.
        revision = self.revision.lower()
        if len(revision) == 40 and all(c in "0123456789abcdef" for c in revision):
            refspec = revision
        else:
            refspec = "+refs/tags/%s:refs/tags/%s" % (self.revision, self.revision)
        run(["git", "fetch"] + gitQuiet() + ["--depth=1", "--no-tags", url, refspec], cwd=path)

    def fetchAll(self, url, path, force_arg = []):
        # Checking out a branch name needs the remote that its remote-tracking
        # branch belongs to, which a repository made by "git init" lacks.
        if subprocess.call(["git", "remote", "get-url", "origin"], cwd=path,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) != 0:
            run(["git", "remote", "add", "origin", url], cwd=path)
        unshallow = ["--unshallow"] if self.isShallow(path) else []
        run(["git", "fetch"] + gitQuiet() + force_arg + unshallow + ["--tags", url, "+refs/heads/*:refs/remotes/origin/*"], cwd=path)

    def fetchPinned(self, path, urls, force_arg = []):
        # Fetch only the pinned revision, trying each URL. If every URL fails,
        # because the server refuses to fetch a bare SHA or the pin is not a
        # full SHA or a tag, fetch the full history instead.
        urls = [url for url in urls if url != None]
        for url in urls:
            try:
                self.fetchRevision(url, path)
                return
            except Exception as e:
                logging.debug("%s: fetching %s from %s failed: %s" % (self.baseDir, self.revision, url, e))
        print("%s: cannot fetch only %s, fetching the full history" % (self.baseDir, self.revision))
        for url in urls[:-1]:
            try:
                self.fetchAll(url, path, force_arg)
                return
            except Exception as e:
                logging.debug("%s: fetching the full history from %s failed: %s" % (self.baseDir, url, e))
        self.fetchAll(urls[-1], path, force_arg)

    def isShallow(self, path):
        return subprocess.check_output(["git", "rev-parse", "--is-shallow-repository"], cwd=path).strip() == b"true"

    def hasHead(self, path):
        # False for a repository whose first fetch never completed.
        return subprocess.call(["git", "rev-parse", "--verify", "--quiet", "HEAD^{commit}"], cwd=path,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0

    def checkout(self, url, fullDstPath, force):
        for tag in self.removeTags:
            proc = subprocess.Popen(['git', 'tag', '-l', tag], stdout=subprocess.PIPE, cwd=fullDstPath)
            (stdout, stderr) = proc.communicate()
            if len(stdout) > 0:
                run(["git", "tag", "-d",tag], cwd=fullDstPath)

        force_arg = ['--force'] if force else []
        try:
            # Fails when the pinned revision is not fetched yet, handled below.
            run(["git", "checkout"] + gitQuiet() + force_arg + [self.revision], cwd=fullDstPath,
                stderr=None if args.verbose else subprocess.DEVNULL)
        except Exception:
            logging.debug("couldn't find revision " + self.revision + " locally; fetching")
            # A full clone fetches the full history again. A shallow repository,
            # or one whose first fetch never completed, fetches only the pin.
            if self.isShallow(fullDstPath) or not self.hasHead(fullDstPath):
                self.fetchPinned(fullDstPath, [url], force_arg)
            else:
                self.fetchAll(url, fullDstPath, force_arg)
            run(["git", "checkout"] + gitQuiet() + force_arg + [self.revision], cwd=fullDstPath)

        if(self.patch != ""):
            patchFile = os.path.join(EXTERNAL_DIR, self.patch)
            run(["git", "reset"] + gitQuiet() + ["--hard", "HEAD"], cwd=fullDstPath)
            run(["git", "apply", patchFile], cwd=fullDstPath)

        head = subprocess.check_output(["git", "log", "-1", "--format=%h %s"], cwd=fullDstPath).decode("utf-8", "replace").strip()
        print("%s: HEAD is now at %s" % (os.path.relpath(fullDstPath, os.path.dirname(EXTERNAL_DIR)), head))

    def update (self, cmdProtocol, force = False):
        fullDstPath = os.path.join(EXTERNAL_DIR, self.baseDir, self.extractDir)
        url         = self.httpsUrl
        backupUrl   = self.sshUrl

        # If url is none then start with ssh
        if cmdProtocol == 'ssh' or url == None:
            url       = self.sshUrl
            backupUrl = self.httpsUrl

        # Fetch only the pinned revision, unless --full-clone names this package.
        fullClone = self.baseDir in args.full_clone
        if not os.path.exists(os.path.join(fullDstPath, '.git')) and not fullClone:
            logging.debug("git repository does not exist; fetching only the pinned revision")
            # Wipe leftovers, as for a full clone below.
            forceRemoveTree(fullDstPath)
            os.makedirs(fullDstPath)
            run(["git", "init", "--quiet"], cwd=fullDstPath)
            try:
                self.fetchPinned(fullDstPath, [url, backupUrl])
            except BaseException:
                # Do not leave an empty repository behind, also when interrupted.
                forceRemoveTree(fullDstPath)
                raise

        # A full clone also replaces an existing shallow repository.
        if not os.path.exists(os.path.join(fullDstPath, '.git')) or (fullClone and self.isShallow(fullDstPath)):
            logging.debug("git repository does not exist or is shallow; performing full clone")
            # A non-empty destination without .git (e.g. postCheckout build
            # artifacts or a previous partial clone) makes git clone fail.
            # Wipe it before cloning. CMake builds sometimes leave
            # unreadable/unsearchable directories, so restore permissions first.
            forceRemoveTree(fullDstPath)
            try:
                run(["git", "clone"] + gitQuiet() + ["--no-checkout", url, fullDstPath])
            except Exception:
                if backupUrl != None:
                    forceRemoveTree(fullDstPath)
                    run(["git", "clone"] + gitQuiet() + ["--no-checkout", backupUrl, fullDstPath])

        try:
            self.checkout(url, fullDstPath, force)
            if self.postCheckout:
                if self.baseDir == "vulkan-validationlayers" and SYSTEM_NAME != "Linux":
                    print(f"Skipping post checkout command for {self.baseDir} on {SYSTEM_NAME} platform")
                else:
                    print(f"Running post checkout command for {self.baseDir}: {self.postCheckout}")
                    run(self.postCheckout, shell=True, cwd=fullDstPath)
        except Exception:
            # Checkout may fail here if a clone of the repository already
            # exists but git cannot fetch from the current primary URL.
            # Try the backup URL, if available, before giving up.
            if backupUrl != None:
                self.checkout(backupUrl, fullDstPath, force)
            else:
                raise

def postExtractLibpng (path):
    shutil.copy(os.path.join(path, "scripts", "pnglibconf.h.prebuilt"),
                os.path.join(path, "pnglibconf.h"))

PACKAGES = [
    SourcePackage(
        "https://github.com/madler/zlib/releases/download/v1.2.13/zlib-1.2.13.tar.gz",
        "b3a24de97a8fdbc835b9833169501030b8977031bcb54b3b3ac13740f846ab30",
        "zlib"),
    SourcePackage(
        "https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.50.tar.gz",
        "71158e53cfdf2877bc99bcab33641d78df3f48e6e0daad030afe9cb8c031aa46",
        "libpng",
        postExtract = postExtractLibpng),
    SourceFile(
        "https://raw.githubusercontent.com/baldurk/renderdoc/v1.1/renderdoc/api/app/renderdoc_app.h",
        "renderdoc_app.h",
        "e7b5f0aa5b1b0eadc63a1c624c0ca7f5af133aa857d6a4271b0ef3d0bdb6868e",
        "renderdoc"),
    GitRepo(
        "https://github.com/KhronosGroup/SPIRV-Tools.git",
        "git@github.com:KhronosGroup/SPIRV-Tools.git",
        "1d0401cd2b68ae34cda9ff625bedd1be4ed6214a",
        "spirv-tools"),
    GitRepo(
        "https://github.com/KhronosGroup/glslang.git",
        "git@github.com:KhronosGroup/glslang.git",
        "2ff6f609379ce43c4291c732cf6a19dd2461a680",
        "glslang",
        removeTags = ["main-tot", "master-tot"]),
    GitRepo(
        "https://github.com/KhronosGroup/SPIRV-Headers.git",
        "git@github.com:KhronosGroup/SPIRV-Headers.git",
        "cb42dec3830d3ac67fa449ecdc0c0f73d5e74498",
        "spirv-headers"),
    GitRepo(
        "https://github.com/KhronosGroup/Vulkan-Docs.git",
        "git@github.com:KhronosGroup/Vulkan-Docs.git",
        "01aaacd99480487bf63830959513c5ca8ceb996d",
        "vulkan-docs"),
    GitRepo(
        "https://github.com/KhronosGroup/Vulkan-ValidationLayers.git",
        "git@github.com:KhronosGroup/Vulkan-ValidationLayers.git",
        "1a06355117c974d9d8034e27e08e45f96b80b24f",
        "vulkan-validationlayers",
        postCheckout="python3 scripts/update_deps.py --dir external  --optional tests  --api vulkan"),
    GitRepo(
        "https://github.com/google/amber.git",
        "git@github.com:google/amber.git",
        "c9f1e2871ccbb0b0564c4a33e359801144f6b7c1",
        "amber"),
    GitRepo(
        "https://github.com/open-source-parsers/jsoncpp.git",
        "git@github.com:open-source-parsers/jsoncpp.git",
        "89e2973c754a9c02a49974d839779b151e95afd6",
        "jsoncpp"),
    GitRepo(
        "https://github.com/KhronosGroup/VulkanSC-pcutil.git",
        "git@github.com:KhronosGroup/VulkanSC-pcutil.git",
        "f67d9e8e1c04f179ebeb837d21ab06192ad43fa0",
        "vulkansc-pcutil"),
    GitRepo(
        "https://github.com/KhronosGroup/Vulkan-Video-Samples.git",
        "git@github.com:KhronosGroup/Vulkan-Video-Samples.git",
        "a193f6496760d69afcd39eab4ae63bf32ec8b5e1",
        "vulkan-video-samples"),
    # NOTE: Temporary video generator repo .
    GitRepo(
        "https://github.com/Igalia/video_generator.git",
        "git@github.com:Igalia/video_generator.git",
        "v0.1.1",
        "video_generator"),
]

def parseArgs ():
    versionsForInsecure = ((2,7,9), (3,4,3))
    versionsForInsecureStr = ' or '.join(('.'.join(str(x) for x in v)) for v in versionsForInsecure)

    parser = argparse.ArgumentParser(description = "Fetch external sources")
    parser.add_argument('--clean', dest='clean', action='store_true', default=False,
                        help='Remove sources instead of fetching')
    parser.add_argument('--insecure', dest='insecure', action='store_true', default=False,
                        help="Disable certificate check for external sources."
                        " Minimum python version required " + versionsForInsecureStr)
    parser.add_argument('--protocol', dest='protocol', default='https', choices=['ssh', 'https'],
                        help="Select protocol to checkout git repositories.")
    parser.add_argument('--force', dest='force', action='store_true', default=False,
                        help="Pass --force to git fetch and checkout commands")
    parser.add_argument('--include-vvl', dest='include_vvl', action='store_true', default=False,
                        help='Download the Vulkan Validation Layers')
    parser.add_argument('--full-clone', dest='full_clone', action='append', default=[], metavar='PACKAGE',
                        choices=[pkg.baseDir for pkg in PACKAGES if isinstance(pkg, GitRepo)],
                        help="Fetch the full history, branches and tags of this git package instead of the pinned"
                        " revision only. Converts an existing shallow repository. Can be repeated.")
    parser.add_argument('-j', '--jobs', dest='jobs', type=int, default=None,
                        help="Number of packages fetched at the same time (default: all; 1 fetches them one after another)")
    parser.add_argument("-v", "--verbose",
                        dest="verbose",
                        action="store_true",
                        help="Enable verbose logging")
    args = parser.parse_args()

    if args.insecure:
        for versionItem in versionsForInsecure:
            if (sys.version_info.major == versionItem[0]):
                if sys.version_info < versionItem:
                    parser.error("For --insecure minimum required python version is " +
                                versionsForInsecureStr)
                break

    return args

def gitQuiet():
    # Git prints its progress only in verbose mode; GitRepo.checkout prints
    # one status line per repository instead.
    return [] if args.verbose else ["--quiet"]

def run(*popenargs, **kwargs):
    # Registered so that Ctrl-C can terminate it; no new command starts after Ctrl-C.
    with RUNNING_PROCESSES_LOCK:
        checkStop()
        process = subprocess.Popen(*popenargs, **kwargs)
        RUNNING_PROCESSES.add(process)

    try:
        stdout, stderr = process.communicate(None)
    except KeyboardInterrupt:
        # Terminate the process, wait and propagate.
        process.terminate()
        process.wait()
        raise
    except:
        # With any other exception, we _kill_ the process and propagate.
        process.kill()
        process.wait()
        raise
    finally:
        with RUNNING_PROCESSES_LOCK:
            RUNNING_PROCESSES.discard(process)

    # A command stopped by Ctrl-C must not look like a failure to retry. Ctrl-C
    # can kill the command before the main thread sets STOP, so give it a moment.
    retcode = process.poll()
    if retcode in (-2, 130, 3221225786, -1073741510): # SIGINT, shell SIGINT, Windows STATUS_CONTROL_C_EXIT
        STOP.wait(1.0)
    checkStop()
    if retcode:
        raise subprocess.CalledProcessError(retcode, process.args, output=stdout, stderr=stderr)

def updatePackages (packages):
    # Each package works in its own directory, so they are fetched in parallel.
    executor = concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs or len(packages))
    futures = [(pkg, executor.submit(pkg.update, args.protocol, args.force)) for pkg in packages]
    try:
        # Wait with a timeout, so that Ctrl-C reaches the main thread on every platform.
        pending = set(future for pkg, future in futures)
        while pending:
            done, pending = concurrent.futures.wait(pending, timeout=0.2)
    except KeyboardInterrupt:
        STOP.set()
        for pkg, future in futures:
            future.cancel()
        terminateRunningProcesses()
        executor.shutdown(wait=True)
        raise
    executor.shutdown(wait=True)

    # Report every failed package, not only the first one.
    failures = [(pkg, future.exception()) for pkg, future in futures if future.exception() != None]
    for pkg, e in failures:
        details = ""
        if isinstance(e, subprocess.CalledProcessError) and e.stderr:
            details = "\n" + e.stderr.decode("utf-8", "replace").strip()
        logging.error("%s: %s%s" % (pkg.baseDir, e, details), exc_info=e if args.verbose else None)
    if failures:
        sys.exit("Failed to fetch: %s" % ", ".join(pkg.baseDir for pkg, e in failures))

if __name__ == "__main__":
    args = parseArgs()
    initializeLogger(args.verbose)

    try:
        if args.clean:
            for pkg in PACKAGES:
                pkg.clean()
        else:
            updatePackages([pkg for pkg in PACKAGES if pkg.baseDir != 'vulkan-validationlayers' or args.include_vvl])
    except KeyboardInterrupt:
        sys.exit("") # Returns 1.
