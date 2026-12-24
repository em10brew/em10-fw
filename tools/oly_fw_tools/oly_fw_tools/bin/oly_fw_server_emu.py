#!/usr/local/bin/python
# -*- coding: utf-8 -*-

# ------------------------------------------------------------------------------

# A simple local HTTP server which emulates (partially) the behavior of the
# Olympus firmware update servers:
#   1)	fw01.olympus-imaging.com	:   XML request/response server.
#   2)  dl01.olympus-imaging.com    :   Firmware binary file server.
#
# Allows flashing Olympus cameras with arbitrary version firmwares; upgrades,
# downgrades, and modified firmwares (with any version).
#
# To run server type: "python oly_fw_server_emu.py <MYFIRMWARE.BIN>" (keep open)
#
# Add following lines to Windows\System32\drivers\etc\hosts (Windows, editor
# needs to be "Run as administrator"), or /private/etc/hosts (OSX, requires
# root privileges):
# 127.0.0.1     fw01.olympus-imaging.com
# 127.0.0.1     dl01.olympus-imaging.com
#
# Use "ipconfig /flushdns" (Windows) or "lookupd -flushcache" (OSX); or reboot.
#
# In web browser go to test pages:
# http://fw01.olympus-imaging.com/test.html
# http://dl01.olympus-imaging.com/test.html
# These should show a success message.
#
# Connect camera via USB to host PC (best to disconnect any accessories with
# updatable firmware, such as lenses, flashes, etc.), select "Storage" USB mode
# on camera. Then run Olympus Camera Updater as normal and follow instructions.
#
# The app should always say there's a new version available; e.g. if you have v1.3
# installed, and you give this script a v1.2 firmware file (downgrade), Olympus
# Camera Updater will say there's a new version v1.4 (but after flashing the
# camera will show v1.2; that is, the version stored in the firmware file, not
# the version reported by the server).
#
# Now the server emulator can be killed by pressing ctrl-c.

# ------------------------------------------------------------------------------

# TODOs:
# -	certain fields in fw file, such as model id, version, etc. are actually hex values
#   however in this code they are interpreted as decimal, e.g. 0x0680 in the file
#   is interpreted here as 680
#   note that there currently are no cameras that use a hexidecimal model id/version, 
#	so this may not be needed

# ------------------------------------------------------------------------------

import sys
import os
import datetime
import random
import subprocess
import wsgiref.simple_server
from xml.dom import minidom
import xml_helpers

# ------------------------------------------------------------------------------

# Globals:
gFwFileModelId = -1;		# used to compare file model id with camera model id to avoid flashing with wrong firmware (hopefully the camera's update routines also perform this check)
gFwFileHardwareKind = '';
gFwFileName = '';			# as passed by command line argument
gModelNameTableEMA = {};	# dictionary that relates model id indexes to name strings (bodies)
gModelNameTableL = {};		# dictionary that relates model id indexes to name strings (lenses)

# Because files and pages do not actually exist in a folder structure on a server,
# we keep a list of all urls we serve and to which real (local) resource they correspond.
# The urls are generated on-the-fly depending on the XML request (i.e. depending
# on camera attached to PC).
glServedFiles = {};			# dict of all files currently being served by dl01.olympus-imaging.com
							# format: {http_path : local_fn, ...}
gServedDetailPages = {};	# see above
							# format: {http_path : hard_code_parsed, ...}

# ------------------------------------------------------------------------------

def main():
	print('Olympus firmware update HTTP server emulator v1.0.');
	print('USE AT OWN RISK!');
	print('');

	global gFwFileName;
	if len(sys.argv) < 2:
		print('Unsage: python %s FIRMWARE.BIN' % (os.path.split(sys.argv[0])[1]));
		print('Error: Missing firmware filename argument.')
		sys.exit(1);
	gFwFileName = sys.argv[1];
##	gFwFileName = 'OLY_E_068_1102_0000_0000.BIN';

	print('Loading model name tables...');
	global gModelNameTableEMA;
	global gModelNameTableL;
	gModelNameTableEMA = readModelNameTableFromXml('oly_models_body.xml');
	gModelNameTableL = readModelNameTableFromXml('oly_models_lens.xml');
	print('');

	print('Firmware binary filename: %s' % (gFwFileName));
	print('Validating firmware binary...');
	checkConfiguration();
	print('Camera hardware code: %s%04d' % (gFwFileHardwareKind, gFwFileModelId));
	print('Camera hardware name: %s' % (getModelName(gFwFileModelId, gFwFileHardwareKind).encode('ascii', 'replace')));
	print('');

	print('Initializing HTTP server...');
	port = 80; # default HTTP port
	httpd = wsgiref.simple_server.make_server('', port, runOlyServer);
	print('');

	print('Running HTTP server (press CTRL-C to exit)...');
	print('');
	print('To see if emulated servers are working correctly add entries in hosts file and goto:');
	print('http://fw01.olympus-imaging.com/test.html');
	print('http://dl01.olympus-imaging.com/test.html');
	print('');
	print('HTTP request log:');
	try:
		httpd.serve_forever(); # run until ctrl-c is pressed
	except KeyboardInterrupt, e:
		print('User-initiated termination.');
		pass;

	print('');
	print('Done!');

# ------------------------------------------------------------------------------

def readModelNameTableFromXml(fn):
	if not os.path.exists(fn) or os.path.isdir(fn):
		print('Error: Model id-to-name table file "%s" not found!' % (fn));
		sys.exit(1);

	table = {};
	fh = open(fn, 'rb'); # read as binary, do not bother about encoding (can be inferred by parser)
	mapData = fh.read();
	xdoc = minidom.parseString(mapData);
	xroot = xdoc.childNodes[0]; # <map>
	entries = xml_helpers.getAllChildren(xroot, 'entry');
	for entry in entries:
		modelId = xml_helpers.getFirstChildTextAsInt(entry, 'model_id', -1);
		name = xml_helpers.getFirstChildText(entry, 'name');
		table[modelId] = name;
	fh.close();
	return table;

# ------------------------------------------------------------------------------

def checkConfiguration():
	# Check if local firmware file exists:
	if not os.path.exists(gFwFileName) or os.path.isdir(gFwFileName):
		print('Error: Local firmware file does not exist!');
		sys.exit(1);

	# Validate firmware file/model id using external tool:
	validateCmd = 'oly_fw_manip.exe --unpack --in "%s" --out' % gFwFileName;
	validateProc = subprocess.Popen(validateCmd, stdout = subprocess.PIPE);
	validateResult = validateProc.communicate()[0];

	# Parse tool output:
	validateResultLns = validateResult.splitlines();
	if len(validateResultLns) == 0 or not validateResultLns[-1].startswith('VALIDATE'):
		print('Error: Failed parse firmware validation tool output!');
		sys.exit(1);

	validateResultFields = validateResultLns[-1].split();
	if len(validateResultFields) < 2 or validateResultFields[1] != 'OK':
		print('Error: Firmware file validation failed!');
		sys.exit(1);

	if len(validateResultFields) != 5:
		print('Error: Failed parse firmware validation tool output!');
		sys.exit(1);

	global gFwFileHardwareKind;
	global gFwFileModelId;
	gFwFileHardwareKind = validateResultFields[2];
	gFwFileModelId = int(validateResultFields[3]);

	# Check if modelNameTable/modelId is valid:
	if getModelName(gFwFileModelId, gFwFileHardwareKind) == u'???':
		print('Error: Model ID %s%04d is not listed in model name tables!' % (gFwFileModelHardwareKind, gFwFileModelId));
		sys.exit(1);

# ------------------------------------------------------------------------------

# server run callback
def runOlyServer(environ, start_response):
	path = environ['PATH_INFO'];
	host = environ['HTTP_HOST'];
	meth = environ['REQUEST_METHOD'];

	requestResponseHost = 'fw01.olympus-imaging.com';
	downloadHost = 'dl01.olympus-imaging.com';
##	requestResponseHost = '127.0.0.1'; # FOR TESTING W/ UNMODIFIED HOSTS FILE ONLY
##	downloadHost = '127.0.0.1'; # FOR TESTING W/ UNMODIFIED HOSTS FILE ONLY

	# test page:
	if meth == 'GET' and (host == requestResponseHost or host == downloadHost) and path == '/test.html':
		[status, headers, data] = runTestPageServer(environ);
	# request/response:
	elif meth == 'POST' and host == requestResponseHost and path == '/ww_inform/firmware2.do':
		[status, headers, data] = runXmlRequestResponseServer(environ, downloadHost);
	# file download:
	elif meth == 'GET' and host == downloadHost and path in glServedFiles.keys():
		[status, headers, data] = runFwFileServer(environ, glServedFiles[path]);
	# details page:
	elif meth == 'GET' and host == downloadHost and path in gServedDetailPages.keys():
		[status, headers, data] = runDetailsPageServer(environ, gServedDetailPages[path]);
	# 404:
	else:
##		status = '403 Forbidden';
		status = '404 Not Found';
		if host != requestResponseHost and host != downloadHost and (host == '127.0.0.1' or host == 'localhost'): # also handles case when requestResponseHost/downloadHost are set to 127.0.0.1 for testing without modified hosts file
			data = 'Error: Olympus FW update server emulator does not allow access on localhost, only on routed %s and %s. Edit your hosts file.\n' % (requestResponseHost, downloadHost);
		else:
			data = 'Error: Requested method "%s" to URL "%s%s" not implemented on Olympus FW update server emulator.\n' % (meth, host, path);
		headers = [('content-type', 'text/plain')];
		print(data.rstrip());

	start_response(status, headers);
	return [data];

# ------------------------------------------------------------------------------

def runTestPageServer(environ):
	host = environ['HTTP_HOST'];
	status = '200 OK';
	headers = [('content-type', 'text/html;charset=UTF-8')];
	data = generateHtmlPage(u'Olympus firmware update server emulator', [u'Host: %s' % (host), u'If you can read this message, it means everything is running OK :)']);
	return [status, headers, data];

# ------------------------------------------------------------------------------

def runXmlRequestResponseServer(environ, downloadHost):
	status = '200 OK';

	headers =	[
##					('content-length', '4129'),													# already added by default
					('set-cookie',
						'JSESSIONID=%s; Path=/ww_inform' % generateFakeJSessionId()),			# dunno what this is for (changes per session); probably default thing of Apache and not actively used
##					('keep-alive', 'timeout=5, max=100'),										# hop-by-hop header (not allowed)
					('server', 'Apache/2.2.4 (Unix) mod_jk2/2.0.4'),							# faked
##					('connection', 'Keep-Alive'),												# hop-by-hop header (not allowed)
##					('date', 'Wed, 07 Jul 2010 16:01:20 GMT'),									# already added by default
					('content-type', 'text/xml;charset=UTF-8')
##					('Transfer-Encoding', 'chunked')                                            # (for Viewer 2, not Master 2.2): data is transferred in 1ff8 byte chunks rather than in one go; however wsgiref.simple_server does not support this transfer encoding; Viewer 2 seems to work even without this header
				];

	# handle request:
	requestSize = int(environ['CONTENT_LENGTH']);
	request = environ['wsgi.input'].read(requestSize);
	try:
		[miscInfo, hardwareInfos] = parseXmlRequest(request);
	except Exception, e:
		status = '500 Internal server error';
		headers = [('content-type', 'text/plain')];
		data = 'Error: Failure parsing XML request. Format changed?\n';
		print(data.rstrip());
		print(e);
		#raise; # (in order to produce stack trace on exception, for testing only)
		return [status, headers, data];


	# Generate XML response:
	foundMatch = False;
	data = '';
	data += generateXmlResponseHeader(miscInfo);
	for hardwareInfo in hardwareInfos:
		[xhard_code_parsed, xfirmware_version, xserial_no] = hardwareInfo;
		[makerCode, hardwareKind, modelId, padding1, padding2] = xhard_code_parsed;
		if hardwareKind == 'E' and modelId == gFwFileModelId:
			# Generate valid response, report that the served firmware has a version one higher than
			# the vesion currently installed on the camera (so it will always update), regardless of the
			# true fw version of the file:
			data += generateXmlResponseFirmwareInfo(hardwareInfo, downloadHost, incrementVersion=True, generateEmpty=False);
			foundMatch = True;
		else:
			# Generate an empty response, same version as installed on the camera, no download url, etc.
			# This will mean that the hardware will not be updated.
			data += generateXmlResponseFirmwareInfo(hardwareInfo, downloadHost, incrementVersion=False, generateEmpty=True);
	data += generateXmlResponseFooter();

	if not foundMatch:
		reqModelIds = [];
		for hardwareInfo in hardwareInfos:
			[xhard_code_parsed, xfirmware_version, xserial_no] = hardwareInfo;
			[makerCode, hardwareKind, modelId, padding1, padding2] = xhard_code_parsed;
			reqModelIds.append('%s%04d' % (hardwareKind, modelId));

		print('');
		print('Error: Connected hardware model ID send by Olympus app. does not match firmware file\'s model ID.');
		print('       FW file model ID: "%s" (%s%04d)' % (getModelName(gFwFileModelId, gFwFileHardwareKind).encode('ascii', 'replace'), gFwFileHardwareKind, gFwFileModelId));
		print('       Hardware model ID(s): %s' % (', '.join(reqModelIds)));
		print('');

	return [status, headers, data];

# ------------------------------------------------------------------------------

def runFwFileServer(environ, fnLocalFile):
	status = '200 OK';

	headers =	[
##					('content-length', '24576064'),												# already added by default
					('accept-ranges', 'bytes'),
					('server', 'Apache/2.2.4 (Unix)'),											# faked
					('last-modified', getHttpDateTimeFromFile(fnLocalFile)),
##					('connection', 'close'),													# hop-by-hop header (not allowed) Master 2.2
##					('connection', 'keep-alive'),												# hop-by-hop header (not allowed) Viewer 2
					('etag', generateETagFromFile(fnLocalFile)),								# some kind of string identifying the file resource (arbitrary string, client/server define format among themselves), possibly related to caching; probably default feature of Apache server and not actively used here
##					('date', 'Thu, 08 Jul 2010 12:43:42 GMT'),									# already added by default
 					('content-type', 'application/octet-stream')
## 					('keep-alive', 'timeout=5, max=100')                                        # hop-by-hop header(not allowed) Viewer 2
 				];

	# read file:
	fh = open(fnLocalFile, 'rb');
	data = fh.read();
	fh.close();

	return [status, headers, data];

# ------------------------------------------------------------------------------

def runDetailsPageServer(environ, hardCodeParsed):
	[makerCode, hardwareKind, modelId, padding1, padding2] = hardCodeParsed;
	modelName = getModelName(modelId, hardwareKind);

	status = '200 OK';
	headers =	[('content-type', 'text/html;charset=UTF-8')];
	data = generateHtmlPage(u'[ %s ]' % (modelName), [u'Hacked some stuff.']);

	return [status, headers, data];

# ------------------------------------------------------------------------------

def getHttpFwBinPath(modelId, version):
	return '/OLYMPUS_MASTER/FIRMWARES/0001/%03d0/OLY_E_0%d_%d_0000_0000.BIN' % (modelId, modelId, version);

# ------------------------------------------------------------------------------

def getHttpDetailPath(modelId):
	return '/ww/ud2/ENU/0001/%03d0/index01a.html' % (modelId);

# ------------------------------------------------------------------------------

# taken from: http://deron.meranda.us/python/httpheader/
def getHttpDateTime(dt=None):
	"""Formats a datetime as an HTTP 1.1 Date/Time string.

	Takes a standard Python datetime object and returns a string
	formatted according to the HTTP 1.1 date/time format.

	If no datetime is provided (or None) then the current
	time is used.

	ABOUT TIMEZONES: If the passed in datetime object is naive it is
	assumed to be in UTC already.  But if it has a tzinfo component,
	the returned timestamp string will have been converted to UTC
	automatically.  So if you use timezone-aware datetimes, you need
	not worry about conversion to UTC.

	"""

	if not dt:
		dt = datetime.datetime.utcnow();
	else:
		try:
			dt = dt - dt.utcoffset();
		except:
			pass; # no timezone offset, just assume already in UTC

	s = dt.strftime('%a, %d %b %Y %H:%M:%S GMT');
	return s;

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def getHttpDateTimeFromFile(fn):
	timestamp = os.path.getmtime(fn); # last modified time
	dt = datetime.datetime.utcfromtimestamp(timestamp);
	return getHttpDateTime(dt);

# ------------------------------------------------------------------------------

def generateFakeJSessionId():
	# Generate fake JSESSIONID by generating a 16 byte hex number string.
	length = 16;
	jsid = '';
	for k in range(length):
		jsid += '%x' % (random.randint(0, 255));
	return jsid.upper();

# ------------------------------------------------------------------------------

def generateETagFromFile(fn):
	# Generate a fake ETag string similar to what Apache (probably does):
	# '"inode-size-mtime"'
	# All values are hex numbers.
	# Inode is a file properties specific to Unix file systems, so it has to be faked.
	statinfo = os.stat(fn);

	st_ino = statinfo.st_ino;
	if st_ino == 0:
		st_ino = random.randint(0, 4294967295);
	st_size = statinfo.st_size;
	st_mtime = statinfo.st_mtime;
	return '"%x-%x-%x"' % (st_ino, statinfo.st_size, st_mtime);

# ------------------------------------------------------------------------------

def parseXmlRequest(request):
	xdoc = minidom.parseString(request);
	xroot = xdoc.childNodes[0]; # <firmware_demand>

	# Check XML request format revision:
	xrevision = xml_helpers.getFirstChildTextAsInt(xroot, 'revision', -1);

	if xrevision != 1:
		raise Exception('XML request revision missing or value other than 0001!');

	# Misc. info:
	xmac_address = xml_helpers.getFirstChildText(xroot, 'mac_address');
	xtime = xml_helpers.getFirstChildText(xroot, 'time');
	xlanguage = xml_helpers.getFirstChildText(xroot, 'language');
	xapplication = xml_helpers.getFirstChildText(xroot, 'application');
	xtype = xml_helpers.getFirstChildTextAsInt(xroot, 'type', -1);
	xversion= xml_helpers.getFirstChildTextAsInt(xroot, 'version', -1);
	xos = xml_helpers.getFirstChildText(xroot, 'os');
	xcountry_code = xml_helpers.getFirstChildText(xroot, 'country_code');

	miscInfo = [xrevision, xmac_address, xtime, xlanguage, xapplication, xtype, xversion, xos, xcountry_code];

	# application is normally 'FWUT' / 'OLYMPUS Master2'
	# type 0 ('0000')
	# version 1000 / 2200 / 2300 / etc.
	# os 'WIN' or 'MAC' (?)

	# Hardware info:
	# firmware_demand
	#	hardwares
	#		firmup_mode
	#		hardware_info
	#			hard_code
	#			firmware_version
	#			serial_no
	#			(default_languages)
	#				(code)
	#				(code)
	#				(...)
	#				(code)
	#       hardware_info
	#           ...
	xhardwares = xml_helpers.getFirstChild(xroot, 'hardwares');
	xfirmup_mode = xml_helpers.getFirstChildTextAsInt(xhardwares, 'firmup_mode', -1);
	xhardware_infos = xml_helpers.getAllChildren(xhardwares, 'hardware_info');

	if len(xhardware_infos) == 0:
		raise Exception('XML request no hardware_info element(s)!');

	if xfirmup_mode != 1:
		raise Exception('XML request firmup_mode missing or value other than 1!');

	# get all hardware_info's:
	hardwareInfos = [];
	for xhardware_info in xhardware_infos:
		# mandatory:
		xhard_code_parsed = parseHardCode(xml_helpers.getFirstChildText(xhardware_info, 'hard_code'));
		xfirmware_version = xml_helpers.getFirstChildTextAsInt(xhardware_info, 'firmware_version', -1);
		xserial_no = xml_helpers.getFirstChildText(xhardware_info, 'serial_no');

		# optional:
##		xdefault_languages = xml_helpers.getFirstChild(xhardware_info, 'default_languages');
##		xcodes = xml_helpers.getAllChildrenTexts(xdefault_languages, 'code');

		if xfirmware_version < 1000 or xfirmware_version >= 9900: # >= 1.0.0.0 and < 9.9.0.0 (else we can't do next major version)
			raise Exception('XML request firmware_version missing or invalid (expected value >= 1000)!');

		hardwareInfos.append([xhard_code_parsed, xfirmware_version, xserial_no]);

	return [miscInfo, hardwareInfos];

# ------------------------------------------------------------------------------

import re
# Parse hard_code string to separate fields, e.g.:
# '__OL100100000000' -> '__O' + 'L' + 1001 + 0000 + 0000
# 'OLYE068000000000' -> 'OLY' + 'E' + 0680 + 0000 + 0000
# using regular expressions because of lack of scanf()
def parseHardCode(s):
	[makerCode, hardwareKind, modelId, padding1, padding2] = re.match(r'(\w{3})(\w)(\d{4})(\d{4})(\d{4})', s).groups();
	modelId = int(modelId);
	padding1 = int(padding1);
	padding2 = int(padding2);
	return [makerCode, hardwareKind, modelId, padding1, padding2];

# ------------------------------------------------------------------------------

def getModelName(modelId, hardwareKind):
	modelName = u'???';
	if hardwareKind in ['E', 'M', 'A']:
		if gModelNameTableEMA.has_key(modelId):
			modelName = gModelNameTableEMA[modelId];
	elif hardwareKind in ['L']:
		if gModelNameTableL.has_key(modelId):
			modelName = gModelNameTableL[modelId];
	return modelName;

# ------------------------------------------------------------------------------

def nextMajorVersion(version):
	# version already checked to be >= 1000 and < 9900 in parseXmlRequest()
	assert version >= 1000 and version < 9900, 'Programming error!'
	return (version/100+1)*100;

# ------------------------------------------------------------------------------

def generateXmlResponseHeader(miscInfo):
	[xrevision, xmac_address, xtime, xlanguage, xapplication, xtype, xversion, xos, xcountry_code] = miscInfo;

	regionFlag = 0; # can be switched 0/1 for E/G regions for some models such as E-3 (0 is default)

	response = u"";
	response += u"<?xml version = '1.0' encoding = 'UTF-8'?>\n";
	response += u"<firmware_result>\n";
	response += u"   <revision>%04d</revision>\n" % (xrevision);
	response += u"   <mac_address>%s</mac_address>\n" % (xmac_address);
	response += u"   <time>%s</time>\n" % (xtime);
	response += u"   <application>%s</application>\n" % (xapplication);
	response += u"   <version>%04d%04d</version>\n" % (regionFlag, xversion);
	response += u"   <language>%s</language>\n" % (xlanguage);
	response += u"   <type>%04d</type>\n" % (xtype);
	response += u"   <os>%s</os>\n" % (xos);
	response += u"   <country_code>%s</country_code>\n" % (xcountry_code);
	response += u"   <license_agreement>SOFTWARE LICENSE AGREEMENT\n\nNOTE: Please read the following terms and conditions carefully before downloading this Software. \n\nBy downloading the firmware/software update (hereafter \"Software\") for Olympus Digital or Four Thirds products, you (hereafter \"User\") agree to the following End User License Agreement (EULA) provided by Olympus Imaging Corporation and its licensed vendor (hereafter \"Olympus\"). \n\n1. Subject to the terms and conditions herein contained, Olympus shall grant to User a non-exclusive and non-transferable license to use the Software and the copy thereof (hereinafter, the copy of the Software are included in the Software) only for the purpose of applying to the Olympus products which is introduced and accepted by Olympus.\n\n2. User shall be prohibited to do or perform the following matters.\n(1) To make any copy of the Software, whether in whole or in part, for any other purpose than back-up purpose.\n(2) To sell, distribute or upload the Software, whether in whole or in part. \n(3) To change, modify, reverse engineer, decompile or disassemble the Software, whether in whole or in part.\n(4) To rent, lease or sublicense the Software, whether in whole or in part.\n(5) To export the Software, directly or indirectly, whether in whole or in part, without obtaining necessary approvals of relevant governmental authority in Japan or in any relevant country.\n\n3. Any right, title or interest in and to the Software shall be owned by or vested to Olympus or its licensor respectively. \n\n4. User acknowledges and understands that the software is provided to User on an ''as-is'' basis without warranty of any kind, either expressed or implied, including, but not limited to:\n(1) Warranties for merchantability and/or fitness for a User's particular purpose.\n(2) Warranty for no bug, error, failure or defects in the software; or\n(3) Warranties for non-infringement of rights or interests of any third party, including, but not limited to, intellectual property right.\n\n5. In no event shall Olympus be liable nor responsible for any damages suffered or incurred by User or any other third party (including, but not limited to, general, special, direct, indirect, consequential or incidental loss or damages including damages for loss of business profits, business interruption, loss of business information and the like), arising out of or in connection with the use of the software.\n\n6. If User fails in complying with any terms and conditions under this Agreement, OLYMPUS may terminate this Agreement and seek to remedy for any loss or damage, including damages for loss of business profit, business interpretation, loss of business information and the like) or loss of profit incurred by Olympus, arising out of or in connection with such User's failure.  In such event, User shall immediately destroy or return to Olympus any and all copies thereof, whether in whole or in part.</license_agreement>".replace(u'\n', u'\\n') + u'\n';
	response += u"   <firmwares>\n";

	return response.encode('utf-8');

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def generateXmlResponseFooter():
	response = u"";
	response += u"   </firmwares>\n";
	response += u"</firmware_result>";

	return response.encode('utf-8');

# - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

def generateXmlResponseFirmwareInfo(hardwareInfo, downloadHost, incrementVersion = True, generateEmpty = False):
	# Split arguments:
	[xhard_code_parsed, xfirmware_version, xserial_no] = hardwareInfo;
	[makerCode, hardwareKind, modelId, padding1, padding2] = xhard_code_parsed;

	# Increment version:
	if incrementVersion and not generateEmpty:
		xfirmware_version = nextMajorVersion(xfirmware_version);

	if not generateEmpty:
		# Add file to served files list:
		httpPath = getHttpFwBinPath(modelId, xfirmware_version);
		global glServedFiles;
		glServedFiles[httpPath] = gFwFileName; # overwrites existing values

		# Add details page to served pages list:
		httpPathDetail = getHttpDetailPath(modelId);
		global gServedDetailPages;
		gServedDetailPages[httpPathDetail] = xhard_code_parsed;

	# Compute some values:
	modelName = getModelName(modelId, hardwareKind);

	if generateEmpty:
		fileName = '';
		fileSize = '';
		url = '';
		upDate = '';
		comment = '';
		urlDetail = '';
		extensionComment = '';
	else:
		fileName = os.path.split(httpPath)[1];
		fileSize = '%d' % os.path.getsize(gFwFileName);

		url = 'http://' + downloadHost + httpPath;

		dt = datetime.datetime.utcnow(); # today
		upDate = dt.strftime('%Y/%m/%d');

		comment = 'For more information about the improved features on this camera, click the \"Details\" button.';
		urlDetail = 'http://' + downloadHost + httpPathDetail;

		extensionComment = '---';

	# Generate XML:
	response = u"";
	response += u"      <firmware_info>\n";
	response += u"         <maker_code>%s</maker_code>\n" % (makerCode);
	response += u"         <model_name>%s</model_name>\n" % (modelName);
	response += u"         <model_id>%04d</model_id>\n" % (modelId);
	response += u"         <hardware_kind>%s</hardware_kind>\n" % (hardwareKind);
	response += u"         <version>%04d</version>\n" % (xfirmware_version);
	response += u"         <file_name>%s</file_name>\n" % (fileName);
	response += u"         <file_size>%s</file_size>\n" % (fileSize);
	response += u"         <url>%s</url>\n" % (url);
	response += u"         <up_date>%s</up_date>\n" % (upDate);
	response += u"         <comment>%s</comment>\n" % (comment);
	response += u"         <detail_url>%s</detail_url>\n" % (urlDetail);
	response += u"         <extension_comment>%s</extension_comment>\n" % (extensionComment);
	response += u"      </firmware_info>\n";
	# (skipped <additional_info>'s)

	return response.encode('utf-8');

# ------------------------------------------------------------------------------

def generateHtmlPage(title, bulletPoints):
	html = u'''<html>
<head>
<title>Firmware Update for OLYMPUS DIGITAL CAMERA</title>
</head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8">
<meta http-equiv="Content-Style-Type" content="text/css">
<meta alt="Copyright" content="OLYMPUS CORPORATION">
<meta name="robots" content="noindex,nofollow">
<style type="text/css">
<!--
div {
	width: 480px;
	margin-left:9px;
	margin-bottom:5px;
}
td .title {
	width: 480px;
	margin-left:15px;
	margin-bottom:6px;
	font-size:14px;
	font-weight: bold;
	color:#333333;
}
.titlebar {
	width: 480px;
	margin-bottom:3px;
	font-size:16px;
	background-color: #ffffff;
	font-weight: bold;
	color: #666666;
	padding-left: 3px;
	font-family: "Geneva", "Arial", "Helvetica", "san-serif";
	padding-top: 2px;
	padding-bottom: 2px;
	border: #08107B;
	border-style: solid;
	border-top-width: 0px;
	border-right-width: 0px;
	border-bottom-width: 1px;
	border-left-width: 5px
}
.subtitle {
	font-size:15px;
	font-weight: normal
}
td {
	font-size:12px;
	line-height:130%;
	color:#333333;
	font-weight:normal;
	margin-top:0px;
	margin-bottom:0px;
}
-->
</style>
<body bgcolor="#ffffff" marginheight="0" marginwidth="0" leftmargin="0" topmargin="0">
<div align="center">
  <table>
    <tr>
      <td><table align="center">
          <tr>
            <td><div class="titlebar">Firmware Update for OLYMPUS DIGITAL CAMERA</div></td>
          </tr>
          <tr>
            <td><div class="title">''' + title + '''</div></td>
          </tr>
        </table>
        <div class="title">
          <table>''';

	for bp in bulletPoints:
		html += u'''
            <tr valign="top">
              <td width="10">-
              <td>''' + bp + '''</td>
            </tr>''';

	html += u'''
          </table>
        </div></td>
    </tr>
  </table>
</div>
</body>
</html>''';
	return html.encode('utf-8');

# ------------------------------------------------------------------------------

if __name__ == '__main__':
	main();
